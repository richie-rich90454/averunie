#include "PdfRemediationWriter.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "pdf/accessibility/PdfStructureTree.h"
#include "pdf/security/SignatureInspector.h"

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/Pl_Discard.hh>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#include <qpdf/QPDFTokenizer.hh>
#include <qpdf/QPDFWriter.hh>
#endif

namespace averunie {
namespace {

bool pathsReferToSameFile(const QString &first, const QString &second)
{
    if (first.trimmed().isEmpty() || second.trimmed().isEmpty()) {
        return false;
    }
    const QString left = QFileInfo(first).absoluteFilePath();
    const QString right = QFileInfo(second).absoluteFilePath();
#ifdef Q_OS_WIN
    return left.compare(right, Qt::CaseInsensitive) == 0;
#else
    return left == right;
#endif
}

#ifdef AVERUNIE_HAVE_QPDF

QString objectText(QPDFObjectHandle object)
{
    if (object.isString()) {
        try {
            return QString::fromStdString(object.getUTF8Value()).trimmed();
        } catch (const std::exception &) {
            return QString::fromStdString(object.getStringValue()).trimmed();
        }
    }
    if (object.isName()) {
        QString name = QString::fromStdString(object.getName());
        if (name.startsWith(QLatin1Char('/'))) {
            name.remove(0, 1);
        }
        return name;
    }
    return {};
}

QString objectKey(QPDFObjectHandle object)
{
    const QPDFObjGen id = object.getObjGen();
    return QStringLiteral("%1.%2").arg(id.getObj()).arg(id.getGen());
}

QHash<QString, int> buildPageLookup(QPDF &pdf)
{
    QHash<QString, int> lookup;
    QPDFPageDocumentHelper helper(pdf);
    auto pages = helper.getAllPages();
    int index = 0;
    for (auto &page : pages) {
        lookup.insert(objectKey(page.getObjectHandle()), index);
        ++index;
    }
    return lookup;
}

int pageIndexFor(QPDFObjectHandle object, const QHash<QString, int> &lookup)
{
    if (!object.isDictionary()) {
        return -1;
    }
    const auto found = lookup.constFind(objectKey(object));
    return found == lookup.constEnd() ? -1 : *found;
}

void openPdf(QPDF &pdf, const QString &path, const QString &password)
{
    const std::string filename = path.toStdString();
    const std::string secret = password.toStdString();
    pdf.processFile(filename.c_str(), secret.c_str());
}

std::unexpected<Error> openError(const QString &password)
{
    if (password.isEmpty()) {
        return fail(ErrorCode::PasswordRequired,
                    QStringLiteral("The PDF could not be opened"),
                    QStringLiteral("It may be password protected or damaged. If it is protected, supply the document password."));
    }
    return fail(ErrorCode::InvalidDocument,
                QStringLiteral("The PDF could not be opened"),
                QStringLiteral("The password may be incorrect, or the file may be damaged."));
}

Status writeOutput(QPDF &pdf, const QString &outputPath)
{
    const QFileInfo info(outputPath);
    if (!info.absoluteDir().exists()) {
        return fail(QStringLiteral("Output folder does not exist"), info.absolutePath());
    }

    const QString temporary = outputPath
        + QStringLiteral(".averunie-%1.tmp")
              .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
        const std::string filename = temporary.toStdString();
        QPDFWriter writer(pdf, filename.c_str());
        writer.setStreamDataMode(qpdf_s_compress);
        writer.setObjectStreamMode(qpdf_o_generate);
        writer.write();
    }

    if (QFileInfo::exists(outputPath) && !QFile::remove(outputPath)) {
        QFile::remove(temporary);
        return fail(QStringLiteral("Could not replace the existing output"), outputPath);
    }
    if (!QFile::rename(temporary, outputPath)) {
        QFile::remove(temporary);
        return fail(QStringLiteral("Could not move the output into place"), outputPath);
    }
    return {};
}

QString xmlEscape(const QString &text)
{
    QString escaped;
    escaped.reserve(text.size());
    for (const QChar character : text) {
        switch (character.unicode()) {
        case u'&':
            escaped += QLatin1String("&amp;");
            break;
        case u'<':
            escaped += QLatin1String("&lt;");
            break;
        case u'>':
            escaped += QLatin1String("&gt;");
            break;
        case u'"':
            escaped += QLatin1String("&quot;");
            break;
        case u'\'':
            escaped += QLatin1String("&apos;");
            break;
        default:
            escaped += character;
            break;
        }
    }
    return escaped;
}

/// Replaces an existing dc:title, or inserts one into an existing
/// rdf:Description. Refuses when the packet has neither, so it never mangles an
/// unexpected XMP layout.
bool updateXmpTitle(const QString &packet, const QString &title, QString &updated, QString &reason)
{
    const QString replacement =
        QStringLiteral("<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">%1</rdf:li></rdf:Alt></dc:title>")
            .arg(xmlEscape(title));

    const int start = packet.indexOf(QStringLiteral("<dc:title"));
    if (start >= 0) {
        const int end = packet.indexOf(QStringLiteral("</dc:title>"), start);
        if (end < 0) {
            reason = QStringLiteral("The XMP dc:title element is not closed; it was left untouched.");
            return false;
        }
        updated = packet.left(start) + replacement
            + packet.mid(end + QStringLiteral("</dc:title>").size());
        return true;
    }
    if (packet.contains(QStringLiteral("dc:title="))) {
        reason = QStringLiteral(
            "The XMP packet stores the title as an attribute; Averunie does not rewrite that form.");
        return false;
    }

    const int descriptionEnd = packet.indexOf(QStringLiteral("</rdf:Description>"));
    if (descriptionEnd >= 0) {
        updated = packet.left(descriptionEnd) + QStringLiteral("   ") + replacement
            + QLatin1Char('\n') + packet.mid(descriptionEnd);
        return true;
    }

    reason = QStringLiteral(
        "The XMP packet has no dc:title and no rdf:Description to insert one into.");
    return false;
}

QString mcidKey(int page, int mcid)
{
    return QStringLiteral("%1:%2").arg(page).arg(mcid);
}

/// One structure element that owns a page/MCID pair.
struct ElementOwner
{
    QPDFObjectHandle element;
    QString role;
    QString altText;
};

using OwnerMap = QHash<QString, std::vector<ElementOwner>>;

/// One Table element and every page/MCID pair inside its subtree.
struct TableEntry
{
    QPDFObjectHandle element;
    QSet<QString> mcids;
};

struct StructureOwners
{
    OwnerMap content;
    std::vector<TableEntry> tables;
};

std::vector<ElementOwner> ownersWithRole(const OwnerMap &owners, const QString &key,
                                         StructureRole wanted)
{
    std::vector<ElementOwner> result;
    const auto found = owners.constFind(key);
    if (found == owners.constEnd()) {
        return result;
    }
    for (const ElementOwner &owner : *found) {
        if (classifyStructureRole(owner.role) == wanted) {
            result.push_back(owner);
        }
    }
    return result;
}

std::vector<QPDFObjectHandle> kidHandles(QPDFObjectHandle node)
{
    std::vector<QPDFObjectHandle> kids;
    QPDFObjectHandle list = node.getKey("/K");
    if (list.isArray()) {
        for (int index = 0; index < list.getArrayNItems(); ++index) {
            kids.push_back(list.getArrayItem(index));
        }
    } else if (list.isDictionary()) {
        kids.push_back(list);
    }
    return kids;
}

/// The first /TR in a table's subtree, following /THead and /TBody wrappers.
QPDFObjectHandle findFirstRow(QPDFObjectHandle node, int depth)
{
    if (depth > 16) {
        return {};
    }
    for (QPDFObjectHandle kid : kidHandles(node)) {
        if (!kid.isDictionary()) {
            continue;
        }
        if (objectText(kid.getKey("/S")) == QStringLiteral("TR")) {
            return kid;
        }
        QPDFObjectHandle nested = findFirstRow(kid, depth + 1);
        if (nested.isDictionary()) {
            return nested;
        }
    }
    return {};
}

std::vector<QPDFObjectHandle> rowCells(QPDFObjectHandle row)
{
    std::vector<QPDFObjectHandle> cells;
    for (QPDFObjectHandle kid : kidHandles(row)) {
        if (!kid.isDictionary()) {
            continue;
        }
        const QString role = objectText(kid.getKey("/S"));
        if (role == QStringLiteral("TH") || role == QStringLiteral("TD")) {
            cells.push_back(kid);
        }
    }
    return cells;
}

bool isMarkedContentReference(QPDFObjectHandle object)
{
    return object.isDictionary() && object.getKey("/Type").isName()
        && object.getKey("/Type").getName() == "/MCR";
}

void collectDirectContent(QPDFObjectHandle kid, int elementPage,
                          const QHash<QString, int> &pages,
                          QVector<QPair<int, int>> &pairs)
{
    if (kid.isInteger()) {
        pairs.append({elementPage, static_cast<int>(kid.getIntValue())});
        return;
    }
    if (!isMarkedContentReference(kid)) {
        return;
    }
    QPDFObjectHandle mcid = kid.getKey("/MCID");
    if (!mcid.isInteger()) {
        return;
    }
    int page = elementPage;
    QPDFObjectHandle pageReference = kid.getKey("/Pg");
    if (pageReference.isDictionary()) {
        // An explicit page that cannot be resolved must not fall back to an
        // inherited one: that would be a guess.
        page = pageIndexFor(pageReference, pages);
    }
    pairs.append({page, static_cast<int>(mcid.getIntValue())});
}

void walkStructure(QPDFObjectHandle node, int inheritedPage,
                   const QHash<QString, int> &pages, StructureOwners &owners,
                   std::vector<int> tables)
{
    if (!node.isDictionary()) {
        return;
    }

    int elementPage = inheritedPage;
    if (node.getKey("/Pg").isDictionary()) {
        elementPage = pageIndexFor(node.getKey("/Pg"), pages);
    }

    QVector<QPair<int, int>> direct;
    std::vector<QPDFObjectHandle> children;
    QPDFObjectHandle kids = node.getKey("/K");
    auto handleKid = [&](QPDFObjectHandle kid) {
        if (kid.isInteger() || isMarkedContentReference(kid)) {
            collectDirectContent(kid, elementPage, pages, direct);
        } else if (kid.isDictionary()) {
            children.push_back(kid);
        }
    };
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            handleKid(kids.getArrayItem(index));
        }
    } else if (kids.isInteger() || kids.isDictionary()) {
        handleKid(kids);
    }

    const QString role = objectText(node.getKey("/S"));
    if (classifyStructureRole(role) == StructureRole::Table) {
        owners.tables.push_back(TableEntry{node, {}});
        tables.push_back(static_cast<int>(owners.tables.size()) - 1);
    }

    const QString altText = objectText(node.getKey("/Alt"));
    QSet<QString> seen;
    for (const auto &[page, mcid] : direct) {
        if (page < 0 || mcid < 0) {
            continue;
        }
        const QString key = mcidKey(page, mcid);
        if (seen.contains(key)) {
            continue;
        }
        seen.insert(key);
        owners.content[key].push_back(ElementOwner{node, role, altText});
        for (int tableIndex : tables) {
            owners.tables[static_cast<size_t>(tableIndex)].mcids.insert(key);
        }
    }

    for (QPDFObjectHandle child : children) {
        walkStructure(child, elementPage, pages, owners, tables);
    }
}

StructureOwners scanStructureOwners(QPDF &pdf)
{
    StructureOwners owners;
    const QHash<QString, int> pages = buildPageLookup(pdf);
    QPDFObjectHandle structRoot = pdf.getRoot().getKey("/StructTreeRoot");
    if (!structRoot.isDictionary()) {
        return owners;
    }
    QPDFObjectHandle kids = structRoot.getKey("/K");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            walkStructure(kids.getArrayItem(index), -1, pages, owners, {});
        }
    } else {
        walkStructure(kids, -1, pages, owners, {});
    }
    return owners;
}

/// One place where a structure element owns a page/MCID pair: the element
/// itself, its slot in the parent /K array, and how much content its subtree
/// holds.
struct McidOwner
{
    QPDFObjectHandle element;
    int elementId = -1;
    int arrayIndex = -1;
    int itemIndex = -1;
};

struct StructureScan
{
    QHash<QString, std::vector<McidOwner>> owners;
    std::vector<QPDFObjectHandle> arrays;
    /// Content references in each element's subtree, keyed by element id.
    QHash<int, int> subtreeContent;
    int nextElementId = 0;
};

int collectMcidOwners(QPDFObjectHandle node, int inheritedPage,
                      const QHash<QString, int> &pages, StructureScan &scan,
                      int parentArray, int parentIndex, int elementId)
{
    if (!node.isDictionary()) {
        return 0;
    }

    int elementPage = inheritedPage;
    if (node.getKey("/Pg").isDictionary()) {
        const int resolved = pageIndexFor(node.getKey("/Pg"), pages);
        if (resolved >= 0) {
            elementPage = resolved;
        }
    }

    int contentCount = 0;
    auto record = [&](int page, int mcid) {
        if (page < 0 || mcid < 0) {
            return;
        }
        scan.owners[mcidKey(page, mcid)].push_back(
            McidOwner{node, elementId, parentArray, parentIndex});
        ++contentCount;
    };

    QPDFObjectHandle kids = node.getKey("/K");
    if (kids.isArray()) {
        const int arrayIndex = static_cast<int>(scan.arrays.size());
        scan.arrays.push_back(kids);
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            QPDFObjectHandle kid = kids.getArrayItem(index);
            if (kid.isInteger()) {
                record(elementPage, static_cast<int>(kid.getIntValue()));
            } else if (isMarkedContentReference(kid)) {
                QPDFObjectHandle mcid = kid.getKey("/MCID");
                if (!mcid.isInteger()) {
                    continue;
                }
                int page = elementPage;
                QPDFObjectHandle pageReference = kid.getKey("/Pg");
                if (pageReference.isDictionary()) {
                    page = pageIndexFor(pageReference, pages);
                }
                record(page, static_cast<int>(mcid.getIntValue()));
            } else if (kid.isDictionary()) {
                contentCount += collectMcidOwners(kid, elementPage, pages, scan,
                                                  arrayIndex, index, scan.nextElementId++);
            }
        }
        scan.subtreeContent.insert(elementId, contentCount);
        return contentCount;
    }

    if (kids.isInteger()) {
        record(elementPage, static_cast<int>(kids.getIntValue()));
    } else if (isMarkedContentReference(kids)) {
        QPDFObjectHandle mcid = kids.getKey("/MCID");
        if (mcid.isInteger()) {
            int page = elementPage;
            QPDFObjectHandle pageReference = kids.getKey("/Pg");
            if (pageReference.isDictionary()) {
                page = pageIndexFor(pageReference, pages);
            }
            record(page, static_cast<int>(mcid.getIntValue()));
        }
    } else if (kids.isDictionary()) {
        contentCount += collectMcidOwners(kids, elementPage, pages, scan,
                                          parentArray, parentIndex, scan.nextElementId++);
    }
    scan.subtreeContent.insert(elementId, contentCount);
    return contentCount;
}

StructureScan scanStructure(QPDF &pdf)
{
    StructureScan scan;
    const QHash<QString, int> pages = buildPageLookup(pdf);
    QPDFObjectHandle structRoot = pdf.getRoot().getKey("/StructTreeRoot");
    if (!structRoot.isDictionary()) {
        return scan;
    }
    QPDFObjectHandle kids = structRoot.getKey("/K");
    if (kids.isArray()) {
        const int arrayIndex = static_cast<int>(scan.arrays.size());
        scan.arrays.push_back(kids);
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            collectMcidOwners(kids.getArrayItem(index), -1, pages, scan,
                              arrayIndex, index, scan.nextElementId++);
        }
    } else {
        collectMcidOwners(kids, -1, pages, scan, -1, -1, scan.nextElementId++);
    }
    return scan;
}

/// The page's MCIDs in structure-tree order, as a reader would follow them.
void collectPageMcids(QPDFObjectHandle node, int inheritedPage,
                      const QHash<QString, int> &pages, int wantedPage,
                      QVector<int> &mcids)
{
    if (!node.isDictionary()) {
        return;
    }

    int elementPage = inheritedPage;
    if (node.getKey("/Pg").isDictionary()) {
        const int resolved = pageIndexFor(node.getKey("/Pg"), pages);
        if (resolved >= 0) {
            elementPage = resolved;
        }
    }

    auto handle = [&](QPDFObjectHandle kid, int page) {
        if (kid.isInteger()) {
            if (page == wantedPage) {
                mcids.append(static_cast<int>(kid.getIntValue()));
            }
        } else if (isMarkedContentReference(kid)) {
            QPDFObjectHandle mcid = kid.getKey("/MCID");
            if (!mcid.isInteger()) {
                return;
            }
            int contentPage = page;
            QPDFObjectHandle pageReference = kid.getKey("/Pg");
            if (pageReference.isDictionary()) {
                contentPage = pageIndexFor(pageReference, pages);
            }
            if (contentPage == wantedPage) {
                mcids.append(static_cast<int>(mcid.getIntValue()));
            }
        } else if (kid.isDictionary()) {
            collectPageMcids(kid, page, pages, wantedPage, mcids);
        }
    };

    QPDFObjectHandle kids = node.getKey("/K");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            handle(kids.getArrayItem(index), elementPage);
        }
    } else {
        handle(kids, elementPage);
    }
}

QVector<int> pageStructureMcids(QPDF &pdf, int pageIndex)
{
    QVector<int> mcids;
    const QHash<QString, int> pages = buildPageLookup(pdf);
    QPDFObjectHandle structRoot = pdf.getRoot().getKey("/StructTreeRoot");
    if (!structRoot.isDictionary()) {
        return mcids;
    }
    QPDFObjectHandle kids = structRoot.getKey("/K");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            collectPageMcids(kids.getArrayItem(index), -1, pages, pageIndex, mcids);
        }
    } else {
        collectPageMcids(kids, -1, pages, pageIndex, mcids);
    }
    return mcids;
}

QString decodePdfString(const std::string &bytes)
{
    const auto *data = reinterpret_cast<const unsigned char *>(bytes.data());
    const std::size_t size = bytes.size();
    if (size >= 2 && data[0] == 0xFE && data[1] == 0xFF) {
        QString text;
        for (std::size_t index = 2; index + 1 < size; index += 2) {
            text.append(QChar(static_cast<char16_t>((data[index] << 8) | data[index + 1])));
        }
        return text;
    }
    return QString::fromUtf8(bytes.data(), static_cast<qsizetype>(size));
}

/// Collects the text drawn inside each marked-content item of one page, in
/// content order. Nested marked content attributes text to the innermost MCID,
/// which is the content item a structure element actually references.
class McidTextCollector: public QPDFObjectHandle::TokenFilter
{
public:
    McidTextCollector(QPDFObjectHandle properties, PageMcidContent &page,
                      QHash<int, int> &indexByMcid) :
        m_properties(std::move(properties)),
        m_page(page),
        m_indexByMcid(indexByMcid)
    {
    }

    void handleToken(const QPDFTokenizer::Token &token) override
    {
        const auto type = token.getType();
        if (type == QPDFTokenizer::tt_space || type == QPDFTokenizer::tt_comment) {
            return;
        }
        if (type != QPDFTokenizer::tt_word) {
            m_operands.push_back(token);
            return;
        }
        const std::string op = token.getValue();
        if (op == "BDC" || op == "BMC") {
            pushMarkedContent(op == "BDC");
        } else if (op == "EMC") {
            if (!m_stack.isEmpty()) {
                m_stack.removeLast();
            }
        } else if (op == "Tj" || op == "TJ" || op == "'" || op == "\"") {
            appendShownText(op == "TJ");
        }
        m_operands.clear();
    }

private:
    void pushMarkedContent(bool withProperties)
    {
        int mcid = -1;
        if (withProperties) {
            for (std::size_t index = 0; index + 1 < m_operands.size(); ++index) {
                const auto &operand = m_operands[index];
                if (operand.getType() != QPDFTokenizer::tt_name
                    || operand.getValue() != "/MCID") {
                    continue;
                }
                const auto &value = m_operands[index + 1];
                if (value.getType() == QPDFTokenizer::tt_integer) {
                    mcid = std::atoi(value.getValue().c_str());
                }
                break;
            }
            if (mcid < 0 && m_properties.isDictionary() && !m_operands.empty()
                && m_operands.back().getType() == QPDFTokenizer::tt_name) {
                QString name = QString::fromStdString(m_operands.back().getValue());
                if (!name.startsWith(QLatin1Char('/'))) {
                    name.prepend(QLatin1Char('/'));
                }
                QPDFObjectHandle property = m_properties.getKey(name.toStdString());
                if (property.isDictionary()) {
                    QPDFObjectHandle value = property.getKey("/MCID");
                    if (value.isInteger()) {
                        mcid = static_cast<int>(value.getIntValue());
                    }
                }
            }
        }
        m_stack.append(mcid);
    }

    void appendShownText(bool array)
    {
        QString shown;
        bool inArray = false;
        for (const auto &operand : m_operands) {
            const auto type = operand.getType();
            if (type == QPDFTokenizer::tt_array_open) {
                inArray = true;
            } else if (type == QPDFTokenizer::tt_array_close) {
                inArray = false;
            } else if (type == QPDFTokenizer::tt_string && (!array || inArray)) {
                shown += decodePdfString(operand.getValue());
            }
        }
        if (shown.isEmpty()) {
            return;
        }
        for (int index = m_stack.size() - 1; index >= 0; --index) {
            if (m_stack.at(index) >= 0) {
                addText(m_stack.at(index), shown);
                break;
            }
        }
    }

    void addText(int mcid, const QString &shown)
    {
        int index = m_indexByMcid.value(mcid, -1);
        if (index < 0) {
            index = static_cast<int>(m_page.items.size());
            McidContentItem item;
            item.mcid = mcid;
            item.presentInContent = true;
            m_page.items.append(item);
            m_indexByMcid.insert(mcid, index);
        }
        QString &text = m_page.items[index].text;
        if (!text.isEmpty() && !text.endsWith(QLatin1Char(' '))
            && !shown.startsWith(QLatin1Char(' '))) {
            text += QLatin1Char(' ');
        }
        text += shown;
    }

    QPDFObjectHandle m_properties;
    PageMcidContent &m_page;
    QHash<int, int> &m_indexByMcid;
    std::vector<QPDFTokenizer::Token> m_operands;
    QVector<int> m_stack;
};

McidContentItem &recordMcid(PageMcidContent &page, QHash<int, int> &indexByMcid, int mcid)
{
    int index = indexByMcid.value(mcid, -1);
    if (index < 0) {
        index = static_cast<int>(page.items.size());
        McidContentItem item;
        item.mcid = mcid;
        page.items.append(item);
        indexByMcid.insert(mcid, index);
    }
    return page.items[index];
}

QString roleOfOwner(QPDFObjectHandle reference)
{
    QPDFObjectHandle element = reference;
    if (element.isArray()) {
        element = element.getArrayNItems() > 0 ? element.getArrayItem(0) : QPDFObjectHandle();
    }
    if (!element.isDictionary()) {
        return {};
    }
    return objectText(element.getKey("/S"));
}

QPDFObjectHandle parentTreeEntry(QPDF &pdf, QPDFObjectHandle page)
{
    QPDFObjectHandle structParents = page.getKey("/StructParents");
    if (!structParents.isInteger()) {
        return {};
    }
    const int wanted = static_cast<int>(structParents.getIntValue());
    QPDFObjectHandle parentTree =
        pdf.getRoot().getKey("/StructTreeRoot").getKey("/ParentTree");
    if (parentTree.isArray()) {
        if (wanted >= 0 && wanted < parentTree.getArrayNItems()) {
            return parentTree.getArrayItem(wanted);
        }
        return {};
    }
    if (parentTree.isDictionary()) {
        QPDFObjectHandle numbers = parentTree.getKey("/Nums");
        if (!numbers.isArray()) {
            return {};
        }
        for (int index = 0; index + 1 < numbers.getArrayNItems(); index += 2) {
            QPDFObjectHandle key = numbers.getArrayItem(index);
            if (key.isInteger() && key.getIntValue() == wanted) {
                return numbers.getArrayItem(index + 1);
            }
        }
    }
    return {};
}

QHash<int, PageMcidContent> collectPageMcidContent(QPDF &pdf)
{
    QHash<int, PageMcidContent> result;
    const StructureOwners owners = scanStructureOwners(pdf);
    QPDFPageDocumentHelper helper(pdf);
    auto pages = helper.getAllPages();
    int pageIndex = 0;
    for (auto &pageObject : pages) {
        QPDFObjectHandle page = pageObject.getObjectHandle();
        PageMcidContent content;
        QHash<int, int> indexByMcid;

        QPDFObjectHandle resources = page.getKey("/Resources");
        QPDFObjectHandle properties =
            resources.isDictionary() ? resources.getKey("/Properties") : QPDFObjectHandle();
        McidTextCollector collector(properties, content, indexByMcid);
        Pl_Discard discard;
        QPDFPageObjectHelper(page).filterContents(&collector, &discard);

        // /StructParents content items list the MCIDs a structure element
        // owns, indexed by MCID. They are merged after the content stream so
        // stream order stays authoritative.
        QPDFObjectHandle entry = parentTreeEntry(pdf, page);
        if (entry.isArray()) {
            for (int mcid = 0; mcid < entry.getArrayNItems(); ++mcid) {
                QPDFObjectHandle reference = entry.getArrayItem(mcid);
                if (reference.isNull()) {
                    continue;
                }
                McidContentItem &item = recordMcid(content, indexByMcid, mcid);
                if (item.ownerRole.isEmpty()) {
                    item.ownerRole = roleOfOwner(reference);
                }
            }
        }

        // /K entries are the last source: an MCID the structure tree
        // references but the content stream never marks still counts as
        // present, in structure order.
        for (int mcid : pageStructureMcids(pdf, pageIndex)) {
            recordMcid(content, indexByMcid, mcid);
        }

        for (McidContentItem &item : content.items) {
            const auto found = owners.content.constFind(mcidKey(pageIndex, item.mcid));
            if (found != owners.content.constEnd() && found->size() == 1
                && item.ownerRole.isEmpty()) {
                item.ownerRole = found->front().role;
            }
        }
        result.insert(pageIndex, content);
        ++pageIndex;
    }
    return result;
}

QString mcidListText(const QVector<int> &mcids)
{
    QStringList parts;
    parts.reserve(mcids.size());
    for (int mcid : mcids) {
        parts.append(QString::number(mcid));
    }
    return parts.join(QStringLiteral(", "));
}

QString boolText(QPDFObjectHandle object)
{
    if (!object.isBool()) {
        return {};
    }
    return object.getBoolValue() ? QStringLiteral("true") : QStringLiteral("false");
}

#endif // AVERUNIE_HAVE_QPDF

/// Splits a source reference into an optional page and an MCID. Accepted forms
/// are `mcid:<n>`, `mcid=<n>`, an optional `page:<p>` qualifier, or a bare
/// integer.
bool parseSourceReference(const QString &reference, int &pageIndex, int &mcid)
{
    pageIndex = -1;
    mcid = -1;
    const QString trimmed = reference.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }
    bool ok = false;
    const int bare = trimmed.toInt(&ok);
    if (ok) {
        mcid = bare;
        return true;
    }

    QString separated = trimmed;
    for (qsizetype index = 0; index < separated.size(); ++index) {
        if (!separated.at(index).isLetterOrNumber()) {
            separated[index] = QLatin1Char(' ');
        }
    }
    const QStringList parts = separated.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (int index = 0; index + 1 < parts.size(); ++index) {
        bool valueOk = false;
        const int value = parts.at(index + 1).toInt(&valueOk);
        if (!valueOk) {
            continue;
        }
        const QString key = parts.at(index).toLower();
        if (key == QStringLiteral("mcid")) {
            mcid = value;
        } else if (key == QStringLiteral("page")) {
            pageIndex = value;
        }
    }
    return mcid >= 0;
}

} // namespace

const McidContentItem *PageMcidContent::find(int mcid) const
{
    for (const McidContentItem &item : items) {
        if (item.mcid == mcid) {
            return &item;
        }
    }
    return nullptr;
}

int BlockMcidMapping::mcidFor(quint64 blockId) const
{
    const auto found = blockMcids.constFind(blockId);
    return found == blockMcids.constEnd() ? -1 : *found;
}

Result<QHash<int, PageMcidContent>> readPageMcidContent(
    const QString &pdfPath, const QString &password)
{
#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(pdfPath);
    Q_UNUSED(password);
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF marked content is not available"),
                PdfRemediationWriter::unavailableReason());
#else
    if (!QFileInfo(pdfPath).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), pdfPath);
    }
    QPDF pdf;
    try {
        openPdf(pdf, pdfPath, password);
    } catch (const std::exception &) {
        return openError(password);
    }
    try {
        return collectPageMcidContent(pdf);
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF marked content could not be read"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

BlockMcidMapping mapBlocksToMcids(
    const Document &document, const QHash<int, PageMcidContent> &pages)
{
    BlockMcidMapping mapping;
    for (int pageIndex = 0; pageIndex < document.pages.size(); ++pageIndex) {
        const Page &page = document.pages.at(pageIndex);
        const PageMcidContent content = pages.value(pageIndex);
        for (const Block &block : page.blocks) {
            int referencePage = -1;
            int referenceMcid = -1;
            if (parseSourceReference(block.sourceReference, referencePage, referenceMcid)) {
                if (referencePage >= 0 && referencePage != pageIndex) {
                    mapping.unmapped.append(
                        {block.id, pageIndex,
                         QStringLiteral("The source reference names page %1 but the block is "
                                        "on page %2.")
                             .arg(referencePage + 1)
                             .arg(pageIndex + 1)});
                    continue;
                }
                if (content.contains(referenceMcid)) {
                    mapping.blockMcids.insert(block.id, referenceMcid);
                } else {
                    mapping.unmapped.append(
                        {block.id, pageIndex,
                         QStringLiteral("The source reference names MCID %1, which page %2 "
                                        "does not record.")
                             .arg(referenceMcid)
                             .arg(pageIndex + 1)});
                }
                continue;
            }

            const QString text = block.text.simplified();
            int matches = 0;
            int matchedMcid = -1;
            if (!text.isEmpty()) {
                for (const McidContentItem &item : content.items) {
                    if (item.text.simplified() == text) {
                        ++matches;
                        matchedMcid = item.mcid;
                    }
                }
            }
            if (matches == 1) {
                mapping.blockMcids.insert(block.id, matchedMcid);
            } else if (matches == 0) {
                mapping.unmapped.append(
                    {block.id, pageIndex,
                     text.isEmpty()
                         ? QStringLiteral("The block has no source reference and no text to "
                                          "match.")
                         : QStringLiteral("No marked-content text on page %1 matches the "
                                          "block's text.")
                               .arg(pageIndex + 1)});
            } else {
                mapping.unmapped.append(
                    {block.id, pageIndex,
                     QStringLiteral("%1 marked-content items on page %2 share the block's "
                                    "text; the mapping is ambiguous.")
                         .arg(matches)
                         .arg(pageIndex + 1)});
            }
        }
    }
    return mapping;
}

Status PdfRemediationRequest::validate() const
{
    if (inputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to remediate."));
    }
    if (outputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No output path"),
                    QStringLiteral("Choose where to write the remediated PDF."));
    }
    if (pathsReferToSameFile(inputPath, outputPath)) {
        return fail(QStringLiteral("Output would overwrite the input"),
                    QStringLiteral("Choose a different output path; Averunie never overwrites the source document."));
    }
    for (const FigureAltTextRemediation &figure : figureAltTexts) {
        if (figure.pageIndex < 0) {
            return fail(QStringLiteral("Invalid figure page"),
                        QStringLiteral("Figure page indexes start at 0."));
        }
        if (figure.mcid < 0) {
            return fail(QStringLiteral("Invalid figure MCID"),
                        QStringLiteral("A figure must be addressed by a non-negative MCID."));
        }
        if (figure.altText.trimmed().isEmpty()) {
            return fail(QStringLiteral("Empty figure description"),
                        QStringLiteral("Enter alternate text for the figure, or leave it out."));
        }
    }
    for (const HeadingLevelRemediation &heading : headingLevels) {
        if (heading.pageIndex < 0 || heading.mcid < 0) {
            return fail(QStringLiteral("Invalid heading target"),
                        QStringLiteral("A heading is addressed by a page index and MCID that both start at 0."));
        }
        if (heading.level < 1 || heading.level > 6) {
            return fail(QStringLiteral("Invalid heading level"),
                        QStringLiteral("Heading levels are 1 through 6."));
        }
    }
    for (const TableHeaderRemediation &header : tableHeaders) {
        if (header.pageIndex < 0 || header.mcid < 0) {
            return fail(QStringLiteral("Invalid table target"),
                        QStringLiteral("A table is addressed by a page index and MCID that both start at 0."));
        }
        if (header.headerColumns.isEmpty()) {
            return fail(QStringLiteral("Empty table header set"),
                        QStringLiteral("Choose at least one column to mark as a header."));
        }
        for (int column : header.headerColumns) {
            if (column < 0) {
                return fail(QStringLiteral("Invalid table column"),
                            QStringLiteral("Table columns start at 0."));
            }
        }
    }
    for (const LinkDescriptionRemediation &link : linkDescriptions) {
        if (link.pageIndex < 0 || link.mcid < 0) {
            return fail(QStringLiteral("Invalid link target"),
                        QStringLiteral("A link is addressed by a page index and MCID that both start at 0."));
        }
        if (link.description.trimmed().isEmpty()) {
            return fail(QStringLiteral("Empty link description"),
                        QStringLiteral("Enter a description for the link, or leave it out."));
        }
    }
    for (const ReadingOrderRemediation &order : readingOrders) {
        if (order.pageIndex < 0) {
            return fail(QStringLiteral("Invalid reading-order page"),
                        QStringLiteral("Reading-order page indexes start at 0."));
        }
        if (order.blockOrder.isEmpty()) {
            return fail(QStringLiteral("Empty reading order"),
                        QStringLiteral("A reading-order remediation needs at least one block id."));
        }
    }
    if (language.trimmed().isEmpty() && title.trimmed().isEmpty() && !setDisplayDocTitle
        && figureAltTexts.isEmpty() && headingLevels.isEmpty() && tableHeaders.isEmpty()
        && linkDescriptions.isEmpty() && readingOrders.isEmpty()) {
        return fail(QStringLiteral("Nothing to remediate"),
                    QStringLiteral("Select at least one remediation to apply."));
    }
    return {};
}

QString PdfRemediationReport::summary() const
{
    QStringList lines;
    lines << QStringLiteral("Input: %1").arg(inputPath);
    lines << QStringLiteral("Output: %1").arg(outputPath);
    if (pageCount >= 0) {
        lines << QStringLiteral("Pages: %1").arg(pageCount);
    }
    lines << QStringLiteral("Remediations applied: %1").arg(appliedCount());
    for (const RemediationEntry &entry : applied) {
        lines << QStringLiteral("- applied %1: %2").arg(entry.kind, entry.detail);
    }
    lines << QStringLiteral("Remediations skipped: %1").arg(skippedCount());
    for (const RemediationEntry &entry : skipped) {
        lines << QStringLiteral("- skipped %1: %2").arg(entry.kind, entry.detail);
    }
    if (outputReopened) {
        lines << QStringLiteral(
                     "Output reopened: page count %1, language %2, title %3, alt texts %4, "
                     "headings %5, table headers %6, link descriptions %7, reading orders %8.")
                     .arg(pageCountMatches ? QStringLiteral("verified")
                                           : QStringLiteral("mismatch"),
                          languageReadBack ? QStringLiteral("verified")
                                           : QStringLiteral("not verified"),
                          titleReadBack ? QStringLiteral("verified")
                                        : QStringLiteral("not verified"))
                     .arg(altTextsReadBack)
                     .arg(headingLevelsReadBack)
                     .arg(tableHeadersReadBack)
                     .arg(linkDescriptionsReadBack)
                     .arg(readingOrdersReadBack);
    }
    if (!warning.isEmpty()) {
        lines << warning;
    }
    for (const QString &note : notes) {
        lines << note;
    }
    return lines.join(QLatin1Char('\n'));
}

bool PdfRemediationWriter::isAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

QString PdfRemediationWriter::unavailableReason()
{
#ifdef AVERUNIE_HAVE_QPDF
    return {};
#else
    return QStringLiteral(
        "This build was compiled without qpdf, so PDF remediations cannot be written. "
        "Install qpdf and rebuild.");
#endif
}

Result<PdfRemediationReport> PdfRemediationWriter::write(const PdfRemediationRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.inputPath).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.inputPath);
    }

#ifndef AVERUNIE_HAVE_QPDF
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF remediation writing is not available"),
                unavailableReason());
#else
    bool signaturePresent = false;
    int signatureCount = 0;
    QString signatureWarning;
    if (const auto inspection = SignatureInspector::inspect({request.inputPath, request.password})) {
        signaturePresent = inspection->isSigned();
        signatureCount = inspection->signedFieldCount();
        signatureWarning = inspection->modificationWarning();
    }
    if (signaturePresent && !request.allowSignatureInvalidation) {
        return fail(ErrorCode::General,
                    QStringLiteral("The document is signed"),
                    (signatureWarning.isEmpty()
                         ? signedPdfModificationWarning(signatureCount)
                         : signatureWarning)
                        + QStringLiteral(" Set allowSignatureInvalidation to remediate anyway."));
    }

    QPDF pdf;
    try {
        openPdf(pdf, request.inputPath, request.password);
    } catch (const std::exception &) {
        return openError(request.password);
    }

    PdfRemediationReport report;
    report.inputPath = QFileInfo(request.inputPath).absoluteFilePath();
    report.outputPath = QFileInfo(request.outputPath).absoluteFilePath();
    report.signaturePresent = signaturePresent;
    report.signatureInvalidated = signaturePresent && request.allowSignatureInvalidation;
    report.warning = report.signatureInvalidated ? signatureWarning : QString();

    QVector<QPair<int, int>> appliedFigureTargets;
    QVector<QString> appliedFigureTexts;
    struct AppliedHeading
    {
        int pageIndex = -1;
        int mcid = -1;
        int level = 0;
    };
    QVector<AppliedHeading> appliedHeadings;
    struct AppliedTableHeader
    {
        int pageIndex = -1;
        int mcid = -1;
        QVector<int> columns;
    };
    QVector<AppliedTableHeader> appliedTableHeaders;
    struct AppliedLinkDescription
    {
        int pageIndex = -1;
        int mcid = -1;
        QString description;
    };
    QVector<AppliedLinkDescription> appliedLinkDescriptions;
    struct AppliedReadingOrder
    {
        int pageIndex = -1;
        QVector<int> mcids;
    };
    QVector<AppliedReadingOrder> appliedReadingOrders;
    QStringList validationProblems;

    try {
        QPDFPageDocumentHelper helper(pdf);
        const int inputPageCount = static_cast<int>(helper.getAllPages().size());
        report.pageCount = inputPageCount;

        QPDFObjectHandle root = pdf.getRoot();

        // The per-page marked content is the verified MCID table every
        // structure remediation is checked against.
        QHash<int, PageMcidContent> markedPages;
        if (!request.figureAltTexts.isEmpty() || !request.headingLevels.isEmpty()
            || !request.tableHeaders.isEmpty() || !request.linkDescriptions.isEmpty()
            || !request.readingOrders.isEmpty()) {
            markedPages = collectPageMcidContent(pdf);
        }
        const auto mcidRecorded = [&markedPages](int page, int mcid) {
            const auto found = markedPages.constFind(page);
            return found != markedPages.constEnd() && found->contains(mcid);
        };
        const auto unrecordedTarget = [&mcidRecorded](RemediationEntry &entry, const QString &kind,
                                                      int page, int mcid) {
            if (mcidRecorded(page, mcid)) {
                return false;
            }
            entry.kind = kind;
            entry.detail = QStringLiteral(
                "MCID %1 is not recorded on page %2; it was not guessed.")
                               .arg(mcid)
                               .arg(page + 1);
            return true;
        };

        if (!request.language.trimmed().isEmpty()) {
            const QString language = request.language.trimmed();
            RemediationEntry entry;
            entry.kind = QStringLiteral("language");
            entry.detail = QStringLiteral("Set the catalog /Lang entry.");
            entry.before = objectText(root.getKey("/Lang"));
            entry.after = language;
            root.replaceKey("/Lang", QPDFObjectHandle::newString(language.toStdString()));
            report.applied.append(entry);
        }

        if (!request.title.trimmed().isEmpty()) {
            const QString title = request.title.trimmed();
            QPDFObjectHandle info = pdf.getTrailer().getKey("/Info");
            if (!info.isDictionary()) {
                info = pdf.makeIndirectObject(QPDFObjectHandle::newDictionary());
                pdf.getTrailer().replaceKey("/Info", info);
            }
            RemediationEntry entry;
            entry.kind = QStringLiteral("title");
            entry.detail = QStringLiteral("Wrote the information dictionary /Title.");
            entry.before = objectText(info.getKey("/Title"));
            entry.after = title;
            info.replaceKey("/Title", QPDFObjectHandle::newUnicodeString(title.toStdString()));
            report.applied.append(entry);

            QPDFObjectHandle metadata = root.getKey("/Metadata");
            if (!metadata.isStream()) {
                report.notes << QStringLiteral(
                    "No XMP metadata packet was found; the title was written only to the information dictionary.");
            } else {
                RemediationEntry xmpEntry;
                xmpEntry.kind = QStringLiteral("xmp-title");
                xmpEntry.after = title;
                QString reason;
                QString updated;
                const auto data = metadata.getStreamData(qpdf_dl_all);
                if (!data) {
                    xmpEntry.detail = QStringLiteral("The XMP packet could not be decoded.");
                    report.skipped.append(xmpEntry);
                } else {
                    const QString packet = QString::fromUtf8(
                        reinterpret_cast<const char *>(data->getBuffer()),
                        static_cast<int>(data->getSize()));
                    if (updateXmpTitle(packet, title, updated, reason)) {
                        QPDFObjectHandle stream = QPDFObjectHandle::newStream(&pdf, updated.toStdString());
                        stream.replaceKey("/Type", QPDFObjectHandle::newName("/Metadata"));
                        stream.replaceKey("/Subtype", QPDFObjectHandle::newName("/XML"));
                        root.replaceKey("/Metadata", stream);
                        xmpEntry.detail = QStringLiteral("Updated the XMP dc:title.");
                        report.applied.append(xmpEntry);
                    } else {
                        xmpEntry.detail = reason;
                        report.skipped.append(xmpEntry);
                    }
                }
            }
        }

        if (request.setDisplayDocTitle) {
            QPDFObjectHandle viewerPreferences = root.getKey("/ViewerPreferences");
            if (!viewerPreferences.isDictionary()) {
                viewerPreferences = pdf.makeIndirectObject(QPDFObjectHandle::newDictionary());
                root.replaceKey("/ViewerPreferences", viewerPreferences);
            }
            RemediationEntry entry;
            entry.kind = QStringLiteral("display-doc-title");
            entry.detail = QStringLiteral("Set ViewerPreferences /DisplayDocTitle.");
            entry.before = boolText(viewerPreferences.getKey("/DisplayDocTitle"));
            entry.after = QStringLiteral("true");
            viewerPreferences.replaceKey("/DisplayDocTitle", QPDFObjectHandle::newBool(true));
            report.applied.append(entry);
        }

        if (!request.figureAltTexts.isEmpty()) {
            const StructureOwners owners = scanStructureOwners(pdf);
            QSet<QString> appliedKeys;
            for (const FigureAltTextRemediation &figure : request.figureAltTexts) {
                RemediationEntry entry;
                entry.kind = QStringLiteral("figure-alt-text");
                entry.after = figure.altText;
                const QString key = mcidKey(figure.pageIndex, figure.mcid);
                if (appliedKeys.contains(key)) {
                    entry.detail = QStringLiteral(
                        "Another proposal already targeted MCID %1 on page %2.")
                                       .arg(figure.mcid)
                                       .arg(figure.pageIndex + 1);
                    report.skipped.append(entry);
                    continue;
                }

                const std::vector<ElementOwner> found =
                    ownersWithRole(owners.content, key, StructureRole::Figure);
                const int count = static_cast<int>(found.size());
                if (count == 0) {
                    entry.detail = QStringLiteral(
                        "No Figure element owns MCID %1 on page %2; it was not guessed.")
                                       .arg(figure.mcid)
                                       .arg(figure.pageIndex + 1);
                    report.skipped.append(entry);
                    continue;
                }
                if (count > 1) {
                    entry.detail = QStringLiteral(
                        "%1 Figure elements own MCID %2 on page %3; the target is ambiguous.")
                                       .arg(count)
                                       .arg(figure.mcid)
                                       .arg(figure.pageIndex + 1);
                    report.skipped.append(entry);
                    continue;
                }

                ElementOwner owner = found.front();
                if (unrecordedTarget(entry, QStringLiteral("figure-alt-text"),
                                     figure.pageIndex, figure.mcid)) {
                    report.skipped.append(entry);
                    continue;
                }
                entry.before = owner.altText;
                entry.detail = QStringLiteral("Set /Alt on the Figure for MCID %1 on page %2.")
                                   .arg(figure.mcid)
                                   .arg(figure.pageIndex + 1);
                owner.element.replaceKey(
                    "/Alt", QPDFObjectHandle::newUnicodeString(figure.altText.toStdString()));
                report.applied.append(entry);
                appliedKeys.insert(key);
                appliedFigureTargets.append({figure.pageIndex, figure.mcid});
                appliedFigureTexts.append(figure.altText);
            }
        }

        if (!request.headingLevels.isEmpty()) {
            const StructureOwners owners = scanStructureOwners(pdf);
            QSet<QString> appliedKeys;
            for (const HeadingLevelRemediation &heading : request.headingLevels) {
                RemediationEntry entry;
                entry.kind = QStringLiteral("heading-level");
                entry.after = QStringLiteral("H%1").arg(heading.level);
                const QString pageText = QString::number(heading.pageIndex + 1);
                const QString key = mcidKey(heading.pageIndex, heading.mcid);
                if (appliedKeys.contains(key)) {
                    entry.detail = QStringLiteral(
                        "Another heading proposal already targeted MCID %1 on page %2.")
                                       .arg(heading.mcid)
                                       .arg(pageText);
                    report.skipped.append(entry);
                    continue;
                }

                const std::vector<ElementOwner> found =
                    ownersWithRole(owners.content, key, StructureRole::Heading);
                const int count = static_cast<int>(found.size());
                if (count == 0) {
                    entry.detail = QStringLiteral(
                        "No heading structure element owns MCID %1 on page %2; it was not guessed.")
                                       .arg(heading.mcid)
                                       .arg(pageText);
                    report.skipped.append(entry);
                    continue;
                }
                if (count > 1) {
                    entry.detail = QStringLiteral(
                        "%1 heading elements own MCID %2 on page %3; the target is ambiguous.")
                                       .arg(count)
                                       .arg(heading.mcid)
                                       .arg(pageText);
                    report.skipped.append(entry);
                    continue;
                }

                ElementOwner owner = found.front();
                if (unrecordedTarget(entry, QStringLiteral("heading-level"),
                                     heading.pageIndex, heading.mcid)) {
                    report.skipped.append(entry);
                    continue;
                }
                entry.before = owner.role;
                if (structureHeadingLevel(owner.role) == heading.level) {
                    entry.detail = QStringLiteral(
                        "The heading on page %1 is already H%2.").arg(pageText).arg(heading.level);
                    report.skipped.append(entry);
                    continue;
                }
                owner.element.replaceKey(
                    "/S", QPDFObjectHandle::newName("/H" + std::to_string(heading.level)));
                entry.detail = QStringLiteral("Changed the heading on page %1 from %2 to H%3.")
                                   .arg(pageText, entry.before)
                                   .arg(heading.level);
                report.applied.append(entry);
                appliedKeys.insert(key);
                appliedHeadings.append({heading.pageIndex, heading.mcid, heading.level});
            }
        }

        if (!request.tableHeaders.isEmpty()) {
            const StructureOwners owners = scanStructureOwners(pdf);
            QSet<QString> handledKeys;
            for (const TableHeaderRemediation &header : request.tableHeaders) {
                const QString pageText = QString::number(header.pageIndex + 1);
                const QString key = mcidKey(header.pageIndex, header.mcid);
                if (handledKeys.contains(key)) {
                    RemediationEntry entry;
                    entry.kind = QStringLiteral("table-header");
                    entry.detail = QStringLiteral(
                        "Another table proposal already targeted MCID %1 on page %2.")
                                       .arg(header.mcid)
                                       .arg(pageText);
                    report.skipped.append(entry);
                    continue;
                }
                handledKeys.insert(key);

                {
                    RemediationEntry presence;
                    if (unrecordedTarget(presence, QStringLiteral("table-header"),
                                         header.pageIndex, header.mcid)) {
                        report.skipped.append(presence);
                        continue;
                    }
                }

                std::vector<TableEntry> matches;
                for (const TableEntry &table : owners.tables) {
                    if (table.mcids.contains(key)) {
                        matches.push_back(table);
                    }
                }
                if (matches.size() != 1) {
                    RemediationEntry entry;
                    entry.kind = QStringLiteral("table-header");
                    entry.detail = matches.empty()
                        ? QStringLiteral(
                              "No Table element contains MCID %1 on page %2; it was not guessed.")
                              .arg(header.mcid)
                              .arg(pageText)
                        : QStringLiteral(
                              "%1 Table elements contain MCID %2 on page %3; the target is ambiguous.")
                              .arg(matches.size())
                              .arg(header.mcid)
                              .arg(pageText);
                    report.skipped.append(entry);
                    continue;
                }

                QPDFObjectHandle row = findFirstRow(matches.front().element, 0);
                if (!row.isDictionary()) {
                    RemediationEntry entry;
                    entry.kind = QStringLiteral("table-header");
                    entry.detail = QStringLiteral(
                        "The Table containing MCID %1 on page %2 has no first row.")
                                       .arg(header.mcid)
                                       .arg(pageText);
                    report.skipped.append(entry);
                    continue;
                }

                const std::vector<QPDFObjectHandle> cells = rowCells(row);
                QVector<int> marked;
                for (int column : header.headerColumns) {
                    if (column < 0 || column >= static_cast<int>(cells.size())) {
                        RemediationEntry entry;
                        entry.kind = QStringLiteral("table-header");
                        entry.after = QString::number(column);
                        entry.detail = QStringLiteral(
                            "Column %1 has no matching cell in the first row on page %2.")
                                           .arg(column)
                                           .arg(pageText);
                        report.skipped.append(entry);
                        continue;
                    }
                    QPDFObjectHandle cell = cells[static_cast<size_t>(column)];
                    cell.replaceKey("/S", QPDFObjectHandle::newName("/TH"));
                    cell.replaceKey("/Scope", QPDFObjectHandle::newName("/Column"));
                    marked.append(column);
                }
                if (marked.isEmpty()) {
                    continue;
                }

                RemediationEntry entry;
                entry.kind = QStringLiteral("table-header");
                entry.before = QStringLiteral("TD");
                entry.after = QStringLiteral("TH /Scope Column");
                QStringList columns;
                for (int column : std::as_const(marked)) {
                    columns.append(QString::number(column));
                }
                entry.detail = QStringLiteral(
                    "Marked first-row columns %1 as header cells on page %2.")
                                   .arg(columns.join(QLatin1String(", ")), pageText);
                report.applied.append(entry);
                appliedTableHeaders.append({header.pageIndex, header.mcid, marked});
            }
        }

        if (!request.linkDescriptions.isEmpty()) {
            const StructureOwners owners = scanStructureOwners(pdf);
            QSet<QString> appliedKeys;
            for (const LinkDescriptionRemediation &link : request.linkDescriptions) {
                RemediationEntry entry;
                entry.kind = QStringLiteral("link-description");
                entry.after = link.description;
                const QString pageText = QString::number(link.pageIndex + 1);
                const QString key = mcidKey(link.pageIndex, link.mcid);
                if (appliedKeys.contains(key)) {
                    entry.detail = QStringLiteral(
                        "Another link proposal already targeted MCID %1 on page %2.")
                                       .arg(link.mcid)
                                       .arg(pageText);
                    report.skipped.append(entry);
                    continue;
                }

                const std::vector<ElementOwner> found =
                    ownersWithRole(owners.content, key, StructureRole::Link);
                const int count = static_cast<int>(found.size());
                if (count == 0) {
                    entry.detail = QStringLiteral(
                        "No Link element owns MCID %1 on page %2; it was not guessed.")
                                       .arg(link.mcid)
                                       .arg(pageText);
                    report.skipped.append(entry);
                    continue;
                }
                if (count > 1) {
                    entry.detail = QStringLiteral(
                        "%1 Link elements own MCID %2 on page %3; the target is ambiguous.")
                                       .arg(count)
                                       .arg(link.mcid)
                                       .arg(pageText);
                    report.skipped.append(entry);
                    continue;
                }

                ElementOwner owner = found.front();
                if (unrecordedTarget(entry, QStringLiteral("link-description"),
                                     link.pageIndex, link.mcid)) {
                    report.skipped.append(entry);
                    continue;
                }
                entry.before = owner.altText;
                if (owner.altText == link.description) {
                    entry.detail = QStringLiteral(
                        "The link on page %1 already has that description.").arg(pageText);
                    report.skipped.append(entry);
                    continue;
                }
                owner.element.replaceKey(
                    "/Alt", QPDFObjectHandle::newUnicodeString(link.description.toStdString()));
                entry.detail = QStringLiteral("Set /Alt on the Link for MCID %1 on page %2.")
                                   .arg(link.mcid)
                                   .arg(pageText);
                report.applied.append(entry);
                appliedKeys.insert(key);
                appliedLinkDescriptions.append({link.pageIndex, link.mcid, link.description});
            }
        }

        if (!request.readingOrders.isEmpty()) {
            StructureScan scan = scanStructure(pdf);
            QSet<int> handledPages;
            for (const ReadingOrderRemediation &order : request.readingOrders) {
                const QString pageText = QString::number(order.pageIndex + 1);
                if (handledPages.contains(order.pageIndex)) {
                    RemediationEntry entry;
                    entry.kind = QStringLiteral("reading-order");
                    entry.detail = QStringLiteral(
                        "Another reading-order proposal already targeted page %1.").arg(pageText);
                    report.skipped.append(entry);
                    continue;
                }
                handledPages.insert(order.pageIndex);

                struct Target
                {
                    int mcid = -1;
                    McidOwner owner;
                };
                QVector<Target> targets;
                QSet<int> seenMcids;
                QSet<int> seenElements;
                for (quint64 blockId : order.blockOrder) {
                    const auto mapped = order.blockMcids.constFind(blockId);
                    if (mapped == order.blockMcids.constEnd() || *mapped < 0) {
                        RemediationEntry entry;
                        entry.kind = QStringLiteral("reading-order");
                        entry.detail = QStringLiteral(
                            "Block %1 on page %2 has no MCID mapping; it was not reordered.")
                                           .arg(blockId)
                                           .arg(pageText);
                        report.skipped.append(entry);
                        continue;
                    }
                    const int mcid = *mapped;
                    if (seenMcids.contains(mcid)) {
                        RemediationEntry entry;
                        entry.kind = QStringLiteral("reading-order");
                        entry.detail = QStringLiteral(
                            "MCID %1 on page %2 was requested twice; the repeat was ignored.")
                                           .arg(mcid)
                                           .arg(pageText);
                        report.skipped.append(entry);
                        continue;
                    }
                    seenMcids.insert(mcid);

                    {
                        RemediationEntry presence;
                        if (unrecordedTarget(presence, QStringLiteral("reading-order"),
                                             order.pageIndex, mcid)) {
                            report.skipped.append(presence);
                            continue;
                        }
                    }

                    const auto found = scan.owners.constFind(mcidKey(order.pageIndex, mcid));
                    const int count = found == scan.owners.constEnd()
                        ? 0
                        : static_cast<int>(found->size());
                    if (count != 1) {
                        RemediationEntry entry;
                        entry.kind = QStringLiteral("reading-order");
                        entry.detail = count == 0
                            ? QStringLiteral(
                                  "No structure element owns MCID %1 on page %2; it was not guessed.")
                                  .arg(mcid)
                                  .arg(pageText)
                            : QStringLiteral(
                                  "%1 structure elements own MCID %2 on page %3; the target is ambiguous.")
                                  .arg(count)
                                  .arg(mcid)
                                  .arg(pageText);
                        report.skipped.append(entry);
                        continue;
                    }

                    const McidOwner owner = found->front();
                    if (owner.arrayIndex < 0) {
                        RemediationEntry entry;
                        entry.kind = QStringLiteral("reading-order");
                        entry.detail = QStringLiteral(
                            "The structure element owning MCID %1 on page %2 has no parent /K array to reorder.")
                                           .arg(mcid)
                                           .arg(pageText);
                        report.skipped.append(entry);
                        continue;
                    }
                    if (scan.subtreeContent.value(owner.elementId, 0) != 1) {
                        RemediationEntry entry;
                        entry.kind = QStringLiteral("reading-order");
                        entry.detail = QStringLiteral(
                            "The structure element owning MCID %1 on page %2 contains several "
                            "content items; moving it would not change only that MCID.")
                                           .arg(mcid)
                                           .arg(pageText);
                        report.skipped.append(entry);
                        continue;
                    }
                    if (seenElements.contains(owner.elementId)) {
                        RemediationEntry entry;
                        entry.kind = QStringLiteral("reading-order");
                        entry.detail = QStringLiteral(
                            "The structure element owning MCID %1 on page %2 was requested twice.")
                                           .arg(mcid)
                                           .arg(pageText);
                        report.skipped.append(entry);
                        continue;
                    }
                    seenElements.insert(owner.elementId);
                    targets.append(Target{mcid, owner});
                }

                if (targets.size() < 2) {
                    continue;
                }

                const int arrayIndex = targets.front().owner.arrayIndex;
                const bool sharedArray = std::all_of(
                    targets.cbegin(), targets.cend(),
                    [arrayIndex](const Target &target) {
                        return target.owner.arrayIndex == arrayIndex;
                    });
                if (!sharedArray) {
                    RemediationEntry entry;
                    entry.kind = QStringLiteral("reading-order");
                    entry.detail = QStringLiteral(
                        "The structure elements for page %1 sit in different /K arrays; "
                        "they were left in place.").arg(pageText);
                    report.skipped.append(entry);
                    continue;
                }

                QVector<int> itemSlots;
                itemSlots.reserve(targets.size());
                for (const Target &target : targets) {
                    itemSlots.append(target.owner.itemIndex);
                }
                std::sort(itemSlots.begin(), itemSlots.end());

                QPDFObjectHandle array = scan.arrays[static_cast<size_t>(arrayIndex)];
                QVector<Target> bySlot = targets;
                std::sort(bySlot.begin(), bySlot.end(),
                          [](const Target &left, const Target &right) {
                              return left.owner.itemIndex < right.owner.itemIndex;
                          });
                QVector<int> currentMcids;
                currentMcids.reserve(bySlot.size());
                for (const Target &target : std::as_const(bySlot)) {
                    currentMcids.append(target.mcid);
                }
                QVector<int> requestedMcids;
                requestedMcids.reserve(targets.size());
                for (const Target &target : targets) {
                    requestedMcids.append(target.mcid);
                }

                RemediationEntry entry;
                entry.kind = QStringLiteral("reading-order");
                entry.before = mcidListText(currentMcids);
                entry.after = mcidListText(requestedMcids);
                if (currentMcids == requestedMcids) {
                    entry.detail = QStringLiteral(
                        "The structure order on page %1 already matches.").arg(pageText);
                    report.skipped.append(entry);
                    continue;
                }

                for (int index = 0; index < itemSlots.size(); ++index) {
                    array.setArrayItem(itemSlots.at(index), targets.at(index).owner.element);
                }
                entry.detail = QStringLiteral(
                    "Reordered the structure tree on page %1 from MCIDs %2 to %3.")
                                   .arg(pageText, entry.before, entry.after);
                report.applied.append(entry);
                appliedReadingOrders.append(AppliedReadingOrder{order.pageIndex, requestedMcids});
            }
        }

        if (const Status status = writeOutput(pdf, request.outputPath); !status) {
            return std::unexpected(status.error());
        }
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The remediations could not be written"),
                    QString::fromUtf8(exception.what()));
    }

    if (!request.validateOutput) {
        return report;
    }

    QPDF reopened;
    try {
        openPdf(reopened, request.outputPath, request.password);
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The written PDF could not be reopened"),
                    QString::fromUtf8(exception.what()));
    }

    try {
        report.outputReopened = true;
        QPDFPageDocumentHelper outputPages(reopened);
        const int outputPageCount = static_cast<int>(outputPages.getAllPages().size());
        report.pageCountMatches = outputPageCount == report.pageCount;
        if (!report.pageCountMatches) {
            validationProblems << QStringLiteral("Expected %1 pages but found %2.")
                                      .arg(report.pageCount)
                                      .arg(outputPageCount);
        }

        QPDFObjectHandle outputRoot = reopened.getRoot();
        if (!request.language.trimmed().isEmpty()) {
            const QString readBack = objectText(outputRoot.getKey("/Lang"));
            report.languageReadBack = readBack == request.language.trimmed();
            if (!report.languageReadBack) {
                validationProblems << QStringLiteral("The /Lang entry read back as \"%1\".")
                                          .arg(readBack);
            }
        }
        if (!request.title.trimmed().isEmpty()) {
            const QString readBack =
                objectText(reopened.getTrailer().getKey("/Info").getKey("/Title"));
            report.titleReadBack = readBack == request.title.trimmed();
            if (!report.titleReadBack) {
                validationProblems << QStringLiteral("The /Title entry read back as \"%1\".")
                                          .arg(readBack);
            }
        }
        if (!appliedFigureTargets.isEmpty() || !appliedHeadings.isEmpty()
            || !appliedTableHeaders.isEmpty() || !appliedLinkDescriptions.isEmpty()) {
            const StructureOwners outputOwners = scanStructureOwners(reopened);
            for (int index = 0; index < appliedFigureTargets.size(); ++index) {
                const auto &[page, mcid] = appliedFigureTargets.at(index);
                const std::vector<ElementOwner> found = ownersWithRole(
                    outputOwners.content, mcidKey(page, mcid), StructureRole::Figure);
                const bool matches = found.size() == 1
                    && found.front().altText == appliedFigureTexts.at(index);
                if (matches) {
                    ++report.altTextsReadBack;
                } else {
                    validationProblems << QStringLiteral(
                        "The alternate text for MCID %1 on page %2 could not be read back.")
                                              .arg(mcid)
                                              .arg(page + 1);
                }
            }
            for (const AppliedHeading &heading : std::as_const(appliedHeadings)) {
                const std::vector<ElementOwner> found = ownersWithRole(
                    outputOwners.content, mcidKey(heading.pageIndex, heading.mcid),
                    StructureRole::Heading);
                const bool matches = found.size() == 1
                    && structureHeadingLevel(found.front().role) == heading.level;
                if (matches) {
                    ++report.headingLevelsReadBack;
                } else {
                    validationProblems << QStringLiteral(
                        "The heading level for MCID %1 on page %2 could not be read back.")
                                              .arg(heading.mcid)
                                              .arg(heading.pageIndex + 1);
                }
            }
            for (const AppliedTableHeader &header : std::as_const(appliedTableHeaders)) {
                const QString key = mcidKey(header.pageIndex, header.mcid);
                std::vector<TableEntry> matches;
                for (const TableEntry &table : outputOwners.tables) {
                    if (table.mcids.contains(key)) {
                        matches.push_back(table);
                    }
                }
                bool ok = matches.size() == 1;
                if (ok) {
                    QPDFObjectHandle row = findFirstRow(matches.front().element, 0);
                    const std::vector<QPDFObjectHandle> cells =
                        row.isDictionary() ? rowCells(row) : std::vector<QPDFObjectHandle>{};
                    for (int column : header.columns) {
                        if (column < 0 || column >= static_cast<int>(cells.size())) {
                            ok = false;
                            break;
                        }
                        QPDFObjectHandle cell = cells[static_cast<size_t>(column)];
                        if (objectText(cell.getKey("/S")) != QStringLiteral("TH")
                            || objectText(cell.getKey("/Scope")) != QStringLiteral("Column")) {
                            ok = false;
                            break;
                        }
                    }
                }
                if (ok) {
                    ++report.tableHeadersReadBack;
                } else {
                    validationProblems << QStringLiteral(
                        "The table headers for MCID %1 on page %2 could not be read back.")
                                              .arg(header.mcid)
                                              .arg(header.pageIndex + 1);
                }
            }
            for (const AppliedLinkDescription &link : std::as_const(appliedLinkDescriptions)) {
                const std::vector<ElementOwner> found = ownersWithRole(
                    outputOwners.content, mcidKey(link.pageIndex, link.mcid),
                    StructureRole::Link);
                const bool matches = found.size() == 1
                    && found.front().altText == link.description;
                if (matches) {
                    ++report.linkDescriptionsReadBack;
                } else {
                    validationProblems << QStringLiteral(
                        "The link description for MCID %1 on page %2 could not be read back.")
                                              .arg(link.mcid)
                                              .arg(link.pageIndex + 1);
                }
            }
        }
        for (const AppliedReadingOrder &order : std::as_const(appliedReadingOrders)) {
            QVector<int> readBack;
            const QSet<int> expected(order.mcids.cbegin(), order.mcids.cend());
            for (int mcid : pageStructureMcids(reopened, order.pageIndex)) {
                if (expected.contains(mcid)) {
                    readBack.append(mcid);
                }
            }
            if (readBack == order.mcids) {
                ++report.readingOrdersReadBack;
            } else {
                validationProblems << QStringLiteral(
                    "The reading order on page %1 read back as %2 instead of %3.")
                                          .arg(order.pageIndex + 1)
                                          .arg(mcidListText(readBack), mcidListText(order.mcids));
            }
        }
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The written PDF could not be validated"),
                    QString::fromUtf8(exception.what()));
    }

    if (!validationProblems.isEmpty()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The written PDF could not be validated"),
                    validationProblems.join(QStringLiteral(" ")));
    }
    return report;
#endif
}

} // namespace averunie
