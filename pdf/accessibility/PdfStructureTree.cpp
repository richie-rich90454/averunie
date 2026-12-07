#include "PdfStructureTree.h"

#include <QFileInfo>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <functional>
#include <string>

#ifdef AVERUNIE_HAVE_QPDF
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#endif

namespace averunie {
namespace {

QString normalizedRole(const QString &role)
{
    QString name = role.trimmed();
    if (name.startsWith(QLatin1Char('/'))) {
        name.remove(0, 1);
    }
    return name;
}

#ifdef AVERUNIE_HAVE_QPDF

constexpr int kMaxStructureDepth = 64;
constexpr int kMaxStructureNodes = 20000;
constexpr int kMaxFormFieldDepth = 64;
constexpr int kMaxFormFields = 20000;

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
        return normalizedRole(QString::fromStdString(object.getName()));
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

int pageIndexFor(QPDFObjectHandle object, const QHash<QString, int> &lookup, int fallback)
{
    if (object.isDictionary()) {
        const auto found = lookup.constFind(objectKey(object));
        if (found != lookup.constEnd()) {
            return *found;
        }
    }
    return fallback;
}

struct StructureConversion
{
    QVector<StructureNode> nodes;
    QVector<int> roots;
    QVector<StructureFormField> formFields;
    bool cycleDetected = false;
    int truncated = 0;
    QStringList notes;
};

int collectStructure(QPDFObjectHandle object, int parentIndex, int inheritedPage,
                     QSet<QString> &path, int depth, const QHash<QString, int> &pages,
                     StructureConversion &out);

void collectKid(QPDFObjectHandle kid, int parentIndex, int parentPage,
                QSet<QString> &path, int depth, const QHash<QString, int> &pages,
                StructureConversion &out)
{
    if (kid.isInteger()) {
        if (parentIndex >= 0) {
            out.nodes[parentIndex].mcids.append(static_cast<int>(kid.getIntValue()));
        }
        return;
    }
    if (!kid.isDictionary()) {
        return;
    }

    const QString type = objectText(kid.getKey("/Type"));
    if (type == QStringLiteral("MCR")) {
        if (parentIndex >= 0) {
            QPDFObjectHandle mcid = kid.getKey("/MCID");
            if (mcid.isInteger()) {
                out.nodes[parentIndex].mcids.append(static_cast<int>(mcid.getIntValue()));
            }
            const int page = pageIndexFor(kid.getKey("/Pg"), pages, parentPage);
            if (out.nodes[parentIndex].pageIndex < 0) {
                out.nodes[parentIndex].pageIndex = page;
            }
        }
        return;
    }
    if (type == QStringLiteral("OBJR")) {
        // An object reference (usually an annotation) carries no structure text.
        return;
    }
    const int childIndex =
        collectStructure(kid, parentIndex, parentPage, path, depth + 1, pages, out);
    if (childIndex < 0) {
        return;
    }
    if (parentIndex >= 0) {
        out.nodes[parentIndex].kids.append(childIndex);
    } else {
        out.roots.append(childIndex);
    }
}

void collectKids(QPDFObjectHandle kids, int parentIndex, int parentPage,
                 QSet<QString> &path, int depth, const QHash<QString, int> &pages,
                 StructureConversion &out)
{
    if (kids.isInteger()) {
        if (parentIndex >= 0) {
            out.nodes[parentIndex].mcids.append(static_cast<int>(kids.getIntValue()));
        }
        return;
    }
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            collectKid(kids.getArrayItem(index), parentIndex, parentPage, path, depth, pages, out);
        }
        return;
    }
    if (kids.isDictionary()) {
        collectKid(kids, parentIndex, parentPage, path, depth, pages, out);
    }
}

int collectStructure(QPDFObjectHandle object, int parentIndex, int inheritedPage,
                     QSet<QString> &path, int depth, const QHash<QString, int> &pages,
                     StructureConversion &out)
{
    if (depth > kMaxStructureDepth || out.nodes.size() >= kMaxStructureNodes) {
        ++out.truncated;
        if (parentIndex >= 0) {
            out.nodes[parentIndex].kids.append(-1);
        }
        return -1;
    }
    if (!object.isDictionary()) {
        return -1;
    }

    const bool indirect = object.isIndirect();
    const QString key = indirect ? objectKey(object) : QString();
    if (indirect && path.contains(key)) {
        out.cycleDetected = true;
        ++out.truncated;
        if (parentIndex >= 0) {
            // A cycle marker keeps the malformed link visible without a node.
            out.nodes[parentIndex].kids.append(-1);
        }
        return -1;
    }
    if (indirect) {
        path.insert(key);
    }

    StructureNode node;
    node.role = objectText(object.getKey("/S"));
    node.altText = objectText(object.getKey("/Alt"));
    node.language = objectText(object.getKey("/Lang"));
    node.tooltip = objectText(object.getKey("/TU"));
    node.pageIndex = pageIndexFor(object.getKey("/Pg"), pages, inheritedPage);

    const int nodeIndex = out.nodes.size();
    out.nodes.append(node);

    collectKids(object.getKey("/K"), nodeIndex, node.pageIndex, path, depth, pages, out);

    if (indirect) {
        path.remove(key);
    }
    return nodeIndex;
}

void collectFormFields(QPDFObjectHandle node, const QString &prefix,
                       const QString &inheritedTooltip, int depth,
                       const QHash<QString, int> &pages, StructureConversion &out)
{
    if (depth > kMaxFormFieldDepth || !node.isDictionary()
        || out.formFields.size() >= kMaxFormFields) {
        return;
    }

    QString name = prefix;
    const QString partial = objectText(node.getKey("/T"));
    if (!partial.isEmpty()) {
        name = prefix.isEmpty() ? partial : prefix + QLatin1Char('.') + partial;
    }
    const QString tooltip =
        node.hasKey("/TU") ? objectText(node.getKey("/TU")) : inheritedTooltip;

    bool hasChildFields = false;
    QPDFObjectHandle kids = node.getKey("/Kids");
    if (kids.isArray()) {
        for (int index = 0; index < kids.getArrayNItems(); ++index) {
            QPDFObjectHandle kid = kids.getArrayItem(index);
            if (!kid.isDictionary()) {
                continue;
            }
            if (kid.hasKey("/T") || kid.hasKey("/FT") || kid.hasKey("/Kids")) {
                hasChildFields = true;
                collectFormFields(kid, name, tooltip, depth + 1, pages, out);
            }
        }
    }

    if (!hasChildFields && node.getKey("/FT").isName()) {
        StructureFormField field;
        field.name = name;
        field.tooltip = tooltip;
        int page = -1;
        if (kids.isArray()) {
            for (int index = 0; index < kids.getArrayNItems(); ++index) {
                QPDFObjectHandle widget = kids.getArrayItem(index);
                if (widget.isDictionary()) {
                    page = pageIndexFor(widget.getKey("/P"), pages, page);
                }
            }
        }
        page = pageIndexFor(node.getKey("/P"), pages, page);
        field.pageIndex = page;
        out.formFields.append(field);
    }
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

#endif // AVERUNIE_HAVE_QPDF

} // namespace

StructureRole classifyStructureRole(const QString &role)
{
    const QString name = normalizedRole(role);
    if (name.isEmpty()) {
        return StructureRole::Unknown;
    }
    if (name == QStringLiteral("Document")) return StructureRole::Document;
    if (name == QStringLiteral("Part")) return StructureRole::Part;
    if (name == QStringLiteral("Sect")) return StructureRole::Section;
    if (name == QStringLiteral("Art")) return StructureRole::Article;
    if (name == QStringLiteral("H") || (name.size() == 2 && name.startsWith(QLatin1Char('H'))
                                       && name.at(1) >= QLatin1Char('1')
                                       && name.at(1) <= QLatin1Char('6'))) {
        return StructureRole::Heading;
    }
    if (name == QStringLiteral("P")) return StructureRole::Paragraph;
    if (name == QStringLiteral("L")) return StructureRole::List;
    if (name == QStringLiteral("LI")) return StructureRole::ListItem;
    if (name == QStringLiteral("Lbl")) return StructureRole::ListLabel;
    if (name == QStringLiteral("LBody")) return StructureRole::ListBody;
    if (name == QStringLiteral("Table")) return StructureRole::Table;
    if (name == QStringLiteral("TR") || name == QStringLiteral("THead")
        || name == QStringLiteral("TBody") || name == QStringLiteral("TFoot")) {
        return StructureRole::TableRow;
    }
    if (name == QStringLiteral("TH")) return StructureRole::TableHeader;
    if (name == QStringLiteral("TD")) return StructureRole::TableData;
    if (name == QStringLiteral("Figure")) return StructureRole::Figure;
    if (name == QStringLiteral("Formula")) return StructureRole::Formula;
    if (name == QStringLiteral("Link")) return StructureRole::Link;
    if (name == QStringLiteral("Form")) return StructureRole::Form;
    if (name == QStringLiteral("Caption")) return StructureRole::Caption;
    if (name == QStringLiteral("Note")) return StructureRole::Note;
    if (name == QStringLiteral("Quote") || name == QStringLiteral("BlockQuote")) {
        return StructureRole::Quote;
    }
    if (name == QStringLiteral("Span")) return StructureRole::Span;
    if (name == QStringLiteral("Ruby")) return StructureRole::Ruby;
    if (name == QStringLiteral("Math")) return StructureRole::Math;
    if (name == QStringLiteral("Artifact")) return StructureRole::Artifact;
    if (name == QStringLiteral("TOC") || name == QStringLiteral("TOCI")
        || name == QStringLiteral("NonStruct") || name == QStringLiteral("Index")
        || name == QStringLiteral("Private")) {
        return StructureRole::Other;
    }
    return StructureRole::Other;
}

QString structureRoleName(StructureRole role)
{
    switch (role) {
    case StructureRole::Unknown: return QStringLiteral("Unknown");
    case StructureRole::Document: return QStringLiteral("Document");
    case StructureRole::Part: return QStringLiteral("Part");
    case StructureRole::Section: return QStringLiteral("Section");
    case StructureRole::Article: return QStringLiteral("Article");
    case StructureRole::Heading: return QStringLiteral("Heading");
    case StructureRole::Paragraph: return QStringLiteral("Paragraph");
    case StructureRole::List: return QStringLiteral("List");
    case StructureRole::ListItem: return QStringLiteral("List item");
    case StructureRole::ListLabel: return QStringLiteral("List label");
    case StructureRole::ListBody: return QStringLiteral("List body");
    case StructureRole::Table: return QStringLiteral("Table");
    case StructureRole::TableRow: return QStringLiteral("Table row");
    case StructureRole::TableHeader: return QStringLiteral("Table header cell");
    case StructureRole::TableData: return QStringLiteral("Table data cell");
    case StructureRole::Figure: return QStringLiteral("Figure");
    case StructureRole::Formula: return QStringLiteral("Formula");
    case StructureRole::Link: return QStringLiteral("Link");
    case StructureRole::Form: return QStringLiteral("Form");
    case StructureRole::Caption: return QStringLiteral("Caption");
    case StructureRole::Note: return QStringLiteral("Note");
    case StructureRole::Quote: return QStringLiteral("Quote");
    case StructureRole::Span: return QStringLiteral("Span");
    case StructureRole::Ruby: return QStringLiteral("Ruby");
    case StructureRole::Math: return QStringLiteral("Math");
    case StructureRole::Artifact: return QStringLiteral("Artifact");
    case StructureRole::Other: return QStringLiteral("Other");
    }
    return QStringLiteral("Unknown");
}

int structureHeadingLevel(const QString &role)
{
    const QString name = normalizedRole(role);
    if (name.size() == 2 && name.startsWith(QLatin1Char('H'))
        && name.at(1) >= QLatin1Char('1') && name.at(1) <= QLatin1Char('6')) {
        return name.at(1).digitValue();
    }
    return 0;
}

PdfStructureTree buildStructureTree(const QVector<StructureNode> &nodes,
                                    const QVector<int> &roots,
                                    StructureLimits limits)
{
    PdfStructureTree tree;
    if (limits.maxDepth <= 0) {
        limits.maxDepth = 1;
    }
    if (limits.maxElements <= 0) {
        limits.maxElements = 1;
    }

    QSet<int> onPath;
    QSet<int> visited;

    std::function<void(int, int, int)> visit = [&](int nodeIndex, int parent, int depth) {
        if (nodeIndex < 0 || nodeIndex >= nodes.size()) {
            ++tree.truncatedBranches;
            if (parent >= 0) {
                tree.elements[parent].malformed = true;
            }
            return;
        }
        if (onPath.contains(nodeIndex)) {
            tree.cycleDetected = true;
            ++tree.truncatedBranches;
            if (parent >= 0) {
                tree.elements[parent].malformed = true;
            }
            return;
        }
        if (visited.contains(nodeIndex)) {
            ++tree.truncatedBranches;
            if (parent >= 0) {
                tree.elements[parent].malformed = true;
            }
            return;
        }
        if (depth > limits.maxDepth || tree.elements.size() >= limits.maxElements) {
            ++tree.truncatedBranches;
            if (parent >= 0) {
                tree.elements[parent].malformed = true;
            }
            return;
        }

        const StructureNode &node = nodes.at(nodeIndex);
        StructureElement element;
        element.index = tree.elements.size();
        element.role = node.role;
        element.roleKind = classifyStructureRole(node.role);
        element.headingLevel = structureHeadingLevel(node.role);
        element.altText = node.altText;
        element.language = node.language;
        element.tooltip = node.tooltip;
        element.pageIndex = node.pageIndex;
        element.mcids = node.mcids;
        element.parent = parent;
        element.malformed = !node.resolved;

        const int elementIndex = tree.elements.size();
        tree.elements.append(element);
        if (parent >= 0) {
            tree.elements[parent].children.append(elementIndex);
        } else {
            tree.roots.append(elementIndex);
        }
        tree.maxDepth = std::max(tree.maxDepth, depth);

        onPath.insert(nodeIndex);
        visited.insert(nodeIndex);
        for (int kid : node.kids) {
            visit(kid, elementIndex, depth + 1);
        }
        onPath.remove(nodeIndex);
    };

    for (int root : roots) {
        visit(root, -1, 1);
    }
    return tree;
}

Status PdfStructureRequest::validate() const
{
    if (path.trimmed().isEmpty()) {
        return fail(QStringLiteral("No input file"),
                    QStringLiteral("Choose a PDF to inspect."));
    }
    return {};
}

bool PdfStructureReader::isAvailable()
{
#ifdef AVERUNIE_HAVE_QPDF
    return true;
#else
    return false;
#endif
}

QString PdfStructureReader::unavailableReason()
{
#ifdef AVERUNIE_HAVE_QPDF
    return {};
#else
    return QStringLiteral("This build was compiled without qpdf, so PDF structure trees cannot be read. Install qpdf and rebuild.");
#endif
}

Result<PdfStructureTree> PdfStructureReader::read(const PdfStructureRequest &request)
{
    if (const Status status = request.validate(); !status) {
        return std::unexpected(status.error());
    }
    if (!QFileInfo(request.path).isFile()) {
        return fail(ErrorCode::FileNotFound, QStringLiteral("PDF not found"), request.path);
    }

#ifndef AVERUNIE_HAVE_QPDF
    Q_UNUSED(request.password);
    return fail(ErrorCode::ExternalToolUnavailable,
                QStringLiteral("PDF structure inspection is not available"),
                unavailableReason());
#else
    QPDF pdf;
    try {
        openPdf(pdf, request.path, request.password);
    } catch (const std::exception &) {
        return openError(request.password);
    }

    try {
        PdfStructureTree tree;
        const QHash<QString, int> pages = buildPageLookup(pdf);
        QPDFObjectHandle root = pdf.getRoot();

        tree.documentLanguage = objectText(root.getKey("/Lang"));
        tree.documentTitle = objectText(pdf.getTrailer().getKey("/Info").getKey("/Title"));

        QPDFObjectHandle markInfo = root.getKey("/MarkInfo");
        if (markInfo.isDictionary()) {
            tree.hasMarkInfo = true;
            QPDFObjectHandle marked = markInfo.getKey("/Marked");
            tree.marked = marked.isBool() && marked.getBoolValue();
        }

        QPDFObjectHandle structRoot = root.getKey("/StructTreeRoot");
        tree.tagged = structRoot.isDictionary();

        StructureConversion conversion;
        if (tree.tagged) {
            tree.structTreeRootLanguage = objectText(structRoot.getKey("/Lang"));
            QSet<QString> path;
            collectKids(structRoot.getKey("/K"), -1, -1, path, 1, pages, conversion);
        }
        collectFormFields(pdf.getRoot().getKey("/AcroForm").getKey("/Fields"), QString(),
                          QString(), 0, pages, conversion);

        PdfStructureTree built =
            buildStructureTree(conversion.nodes, conversion.roots, StructureLimits{});
        built.tagged = tree.tagged;
        built.marked = tree.marked;
        built.hasMarkInfo = tree.hasMarkInfo;
        built.documentTitle = tree.documentTitle;
        built.documentLanguage = tree.documentLanguage;
        built.structTreeRootLanguage = tree.structTreeRootLanguage;
        built.formFields = conversion.formFields;
        built.cycleDetected = conversion.cycleDetected;
        built.truncatedBranches += conversion.truncated;
        built.notes = conversion.notes;

        if (built.cycleDetected) {
            built.notes << QStringLiteral("The structure tree contains a cyclic reference; the cycle was cut off.");
        }
        if (built.truncatedBranches > 0) {
            built.notes << QStringLiteral("%1 structure branch(es) were dropped by the depth or size guard.")
                               .arg(built.truncatedBranches);
        }
        return built;
    } catch (const std::exception &exception) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The PDF structure tree could not be read"),
                    QString::fromUtf8(exception.what()));
    }
#endif
}

} // namespace averunie
