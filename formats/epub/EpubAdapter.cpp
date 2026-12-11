#include "EpubAdapter.h"

#include <QHash>
#include <QSet>
#include <QStringList>

#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include "formats/office/OfficePackage.h"

namespace averunie {
namespace {

// --- Small string helpers ---------------------------------------------------

/// Decodes the percent escapes used in OPF, NCX, nav, and XHTML references.
QString percentDecode(const QString &value)
{
    if (!value.contains(QLatin1Char('%'))) {
        return value;
    }
    QByteArray bytes;
    bytes.reserve(value.size());
    for (qsizetype index = 0; index < value.size(); ++index) {
        const QChar character = value.at(index);
        if (character == QLatin1Char('%') && index + 2 < value.size()) {
            bool highOk = false;
            bool lowOk = false;
            const int high = value.mid(index + 1, 1).toInt(&highOk, 16);
            const int low = value.mid(index + 2, 1).toInt(&lowOk, 16);
            if (highOk && lowOk) {
                bytes.append(static_cast<char>((high << 4) | low));
                index += 2;
                continue;
            }
        }
        if (character.isHighSurrogate() && index + 1 < value.size()
            && value.at(index + 1).isLowSurrogate()) {
            bytes.append(value.mid(index, 2).toUtf8());
            ++index;
        } else {
            bytes.append(QString(character).toUtf8());
        }
    }
    return QString::fromUtf8(bytes);
}

QString stripQueryAndFragment(const QString &href)
{
    QString result = href;
    const qsizetype hash = result.indexOf(QLatin1Char('#'));
    if (hash >= 0) {
        result.truncate(hash);
    }
    const qsizetype query = result.indexOf(QLatin1Char('?'));
    if (query >= 0) {
        result.truncate(query);
    }
    return result;
}

QString hrefFragment(const QString &href)
{
    const qsizetype hash = href.indexOf(QLatin1Char('#'));
    return hash >= 0 ? href.mid(hash + 1) : QString();
}

bool isExternalReference(const QString &href)
{
    const QString lower = href.toLower();
    return href.contains(QStringLiteral("://")) || lower.startsWith(QStringLiteral("mailto:"))
        || lower.startsWith(QStringLiteral("tel:")) || lower.startsWith(QStringLiteral("data:"));
}

// --- A tiny XML tree -------------------------------------------------------

struct XmlNode
{
    QString name;
    QXmlStreamAttributes attributes;
    QString text;
    std::vector<std::unique_ptr<XmlNode>> children;

    [[nodiscard]] bool isText() const { return name.isEmpty(); }
};

std::unique_ptr<XmlNode> parseXmlTree(const QByteArray &data, bool allowEntityReferences,
                                      bool *hadError = nullptr)
{
    XmlLimits limits;
    limits.allowDocumentType = true;
    limits.allowEntityReferences = allowEntityReferences;
    SecureXmlReader reader(data, limits);

    auto root = std::make_unique<XmlNode>();
    root->name = QStringLiteral("#document");
    std::vector<XmlNode *> stack{root.get()};
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (xml.isStartElement()) {
            auto node = std::make_unique<XmlNode>();
            node->name = xml.name().toString();
            node->attributes = xml.attributes();
            XmlNode *raw = node.get();
            stack.back()->children.push_back(std::move(node));
            stack.push_back(raw);
        } else if (xml.isEndElement()) {
            if (stack.size() > 1) {
                stack.pop_back();
            }
        } else if (xml.isCharacters()) {
            auto node = std::make_unique<XmlNode>();
            node->text = xml.text().toString();
            stack.back()->children.push_back(std::move(node));
        } else if (xml.tokenType() == QXmlStreamReader::EntityReference) {
            auto node = std::make_unique<XmlNode>();
            node->text = QStringLiteral(" ");
            stack.back()->children.push_back(std::move(node));
        }
    }
    if (hadError != nullptr) {
        *hadError = reader.hasError();
    }
    return root;
}

const XmlNode *findElement(const XmlNode &node, const QString &name)
{
    for (const auto &child : node.children) {
        if (child->isText()) {
            continue;
        }
        if (child->name == name) {
            return child.get();
        }
        if (const XmlNode *found = findElement(*child, name)) {
            return found;
        }
    }
    return nullptr;
}

QString nodeText(const XmlNode &node)
{
    if (node.isText()) {
        return node.text;
    }
    QString result;
    for (const auto &child : node.children) {
        result += nodeText(*child);
    }
    return result;
}

// --- OPF package -----------------------------------------------------------

struct ManifestItem
{
    QString href;
    QString mediaType;
    QString properties;
};

struct GuideReference
{
    QString type;
    QString title;
    QString href;
};

struct OpfPackage
{
    QString title;
    QString creator;
    QString language;
    QHash<QString, ManifestItem> manifest;
    QStringList spine;
    QString spineToc;
    QVector<GuideReference> guide;
};

QStringList readContainerRootfiles(const OfficePackage &package)
{
    QStringList rootfiles;
    if (!package.hasPart(QStringLiteral("META-INF/container.xml"))) {
        return rootfiles;
    }
    const Result<QByteArray> data = package.readPart(QStringLiteral("META-INF/container.xml"));
    if (!data) {
        return rootfiles;
    }
    const std::unique_ptr<XmlNode> root = parseXmlTree(*data, true);
    std::function<void(const XmlNode &)> walk = [&](const XmlNode &node) {
        for (const auto &child : node.children) {
            if (child->isText()) {
                continue;
            }
            if (child->name == QLatin1String("rootfile")) {
                const QString path =
                    xmlAttribute(child->attributes, QStringLiteral("full-path"));
                if (!path.isEmpty() && !rootfiles.contains(path)) {
                    rootfiles.append(path);
                }
            }
            walk(*child);
        }
    };
    walk(*root);
    return rootfiles;
}

void readMetadata(const XmlNode &metadata, OpfPackage &opf)
{
    for (const auto &child : metadata.children) {
        if (child->isText()) {
            continue;
        }
        const QString &name = child->name;
        const QString text = nodeText(*child).trimmed();
        if (name == QLatin1String("title") && opf.title.isEmpty()) {
            opf.title = text;
        } else if (name == QLatin1String("creator") && opf.creator.isEmpty()) {
            opf.creator = text;
        } else if (name == QLatin1String("language") && opf.language.isEmpty()) {
            opf.language = text;
        }
    }
}

Result<OpfPackage> readOpf(const OfficePackage &package, const QString &opfPath)
{
    const Result<QByteArray> data = package.readPart(opfPath);
    if (!data) {
        return std::unexpected(data.error());
    }
    bool hadError = false;
    const std::unique_ptr<XmlNode> root = parseXmlTree(*data, false, &hadError);
    if (hadError) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Could not read the EPUB package"));
    }

    OpfPackage opf;
    std::function<void(const XmlNode &)> walk = [&](const XmlNode &node) {
        for (const auto &child : node.children) {
            if (child->isText()) {
                continue;
            }
            const QString &name = child->name;
            if (name == QLatin1String("metadata")) {
                readMetadata(*child, opf);
            } else if (name == QLatin1String("manifest")) {
                for (const auto &entry : child->children) {
                    if (entry->isText() || entry->name != QLatin1String("item")) {
                        continue;
                    }
                    ManifestItem item;
                    item.href = xmlAttribute(entry->attributes, QStringLiteral("href"));
                    item.mediaType =
                        xmlAttribute(entry->attributes, QStringLiteral("media-type"));
                    item.properties =
                        xmlAttribute(entry->attributes, QStringLiteral("properties"));
                    const QString id = xmlAttribute(entry->attributes, QStringLiteral("id"));
                    if (!id.isEmpty()) {
                        opf.manifest.insert(id, item);
                    }
                }
            } else if (name == QLatin1String("spine")) {
                opf.spineToc = xmlAttribute(child->attributes, QStringLiteral("toc"));
                for (const auto &entry : child->children) {
                    if (entry->isText() || entry->name != QLatin1String("itemref")) {
                        continue;
                    }
                    const QString idref =
                        xmlAttribute(entry->attributes, QStringLiteral("idref"));
                    if (!idref.isEmpty()) {
                        opf.spine.append(idref);
                    }
                }
            } else if (name == QLatin1String("guide")) {
                for (const auto &entry : child->children) {
                    if (entry->isText() || entry->name != QLatin1String("reference")) {
                        continue;
                    }
                    GuideReference reference;
                    reference.type =
                        xmlAttribute(entry->attributes, QStringLiteral("type"));
                    reference.title =
                        xmlAttribute(entry->attributes, QStringLiteral("title"));
                    reference.href =
                        xmlAttribute(entry->attributes, QStringLiteral("href"));
                    if (!reference.href.isEmpty()) {
                        opf.guide.append(reference);
                    }
                }
            } else {
                walk(*child);
            }
        }
    };
    walk(*root);
    return opf;
}

bool isContentDocument(const QString &mediaType, const QString &part)
{
    return mediaType.contains(QLatin1String("xhtml"))
        || mediaType.contains(QLatin1String("html"))
        || part.endsWith(QLatin1String(".xhtml"), Qt::CaseInsensitive)
        || part.endsWith(QLatin1String(".html"), Qt::CaseInsensitive);
}

/// Resolves an href into the spine page it points at, preferring an exact
/// fragment anchor over the chapter start.
int resolveTarget(const QString &href, const QString &basePart,
                  const QHash<QString, int> &partToPage, const QHash<QString, int> &anchors)
{
    if (href.isEmpty() || isExternalReference(href)) {
        return -1;
    }
    const QString decoded = percentDecode(href);
    const QString fragment = hrefFragment(decoded);
    const QString relative = stripQueryAndFragment(decoded);
    const QString part =
        relative.isEmpty() ? basePart : OfficePackage::resolvePart(basePart, relative);
    if (!fragment.isEmpty()) {
        const int anchored = anchors.value(part + QLatin1Char('#') + fragment, -1);
        if (anchored >= 0) {
            return anchored;
        }
    }
    return partToPage.value(part, -1);
}

// --- XHTML rendering -------------------------------------------------------

struct InlineStyle
{
    int bold = 0;
    int italic = 0;
    int underline = 0;
    int code = 0;
};

struct InlineContent
{
    QString text;
    QVector<TextSpan> spans;
    QVector<ImageData> images;
    QVector<LinkData> links;
};

bool isSkippedElement(const QString &name)
{
    static const QSet<QString> skipped = {
        QStringLiteral("script"), QStringLiteral("style"), QStringLiteral("head"),
        QStringLiteral("title"), QStringLiteral("meta"), QStringLiteral("link"),
        QStringLiteral("base"), QStringLiteral("object"), QStringLiteral("embed"),
        QStringLiteral("iframe"), QStringLiteral("svg"), QStringLiteral("video"),
        QStringLiteral("audio"), QStringLiteral("canvas"), QStringLiteral("noscript"),
        QStringLiteral("template"), QStringLiteral("param"), QStringLiteral("source"),
        QStringLiteral("track"),
    };
    return skipped.contains(name);
}

bool isFlowBlock(const QString &name)
{
    static const QSet<QString> blocks = {
        QStringLiteral("p"),       QStringLiteral("h1"),      QStringLiteral("h2"),
        QStringLiteral("h3"),      QStringLiteral("h4"),      QStringLiteral("h5"),
        QStringLiteral("h6"),      QStringLiteral("ul"),      QStringLiteral("ol"),
        QStringLiteral("li"),      QStringLiteral("table"),   QStringLiteral("blockquote"),
        QStringLiteral("pre"),     QStringLiteral("figure"),  QStringLiteral("figcaption"),
        QStringLiteral("hr"),      QStringLiteral("dl"),      QStringLiteral("dt"),
        QStringLiteral("dd"),      QStringLiteral("div"),     QStringLiteral("section"),
        QStringLiteral("article"), QStringLiteral("header"),  QStringLiteral("footer"),
        QStringLiteral("main"),    QStringLiteral("aside"),   QStringLiteral("nav"),
        QStringLiteral("center"),  QStringLiteral("address"), QStringLiteral("details"),
        QStringLiteral("summary"), QStringLiteral("form"),    QStringLiteral("fieldset"),
    };
    return blocks.contains(name);
}

void appendRun(InlineContent &content, const QString &text, const InlineStyle &style)
{
    if (text.isEmpty()) {
        return;
    }
    TextSpan span;
    span.text = text;
    span.bold = style.bold > 0;
    span.italic = style.italic > 0;
    span.underline = style.underline > 0;
    if (style.code > 0) {
        span.fontFamily = QStringLiteral("monospace");
    }
    if (!content.spans.isEmpty()) {
        TextSpan &last = content.spans.last();
        if (last.bold == span.bold && last.italic == span.italic
            && last.underline == span.underline && last.fontFamily == span.fontFamily) {
            last.text += text;
            content.text += text;
            return;
        }
    }
    content.spans.append(span);
    content.text += text;
}

void trimInline(InlineContent &content)
{
    while (!content.spans.isEmpty()) {
        TextSpan &span = content.spans.first();
        qsizetype index = 0;
        while (index < span.text.size() && span.text.at(index).isSpace()) {
            ++index;
        }
        span.text.remove(0, index);
        if (!span.text.isEmpty()) {
            break;
        }
        content.spans.removeFirst();
    }
    while (!content.spans.isEmpty()) {
        TextSpan &span = content.spans.last();
        qsizetype end = span.text.size();
        while (end > 0 && span.text.at(end - 1).isSpace()) {
            --end;
        }
        span.text.truncate(end);
        if (!span.text.isEmpty()) {
            break;
        }
        content.spans.removeLast();
    }
    QString text;
    for (const TextSpan &span : content.spans) {
        text += span.text;
    }
    content.text = text;
}

class XhtmlRenderer
{
public:
    XhtmlRenderer(DocumentBuilder &builder, QString chapterPart)
        : m_builder(builder)
        , m_chapterPart(std::move(chapterPart))
    {
    }

    void render(const XmlNode &root)
    {
        if (const XmlNode *body = findElement(root, QStringLiteral("body"))) {
            renderFlow(*body, 0, false);
        } else {
            renderFlow(root, 0, false);
        }
    }

private:
    void renderFlow(const XmlNode &container, int listLevel, bool inPre);
    void handleBlock(const XmlNode &node, int listLevel, bool inPre);
    void handleList(const XmlNode &node, int level, bool ordered);
    void renderListItem(const XmlNode &item, int level, const QString &marker);
    void handleTable(const XmlNode &node);
    void renderInlineNode(const XmlNode &node, InlineStyle &style, InlineContent &content);
    void collectText(const XmlNode &node, InlineStyle &style, InlineContent &content);
    void emitContent(InlineContent content, BlockType type, int headingLevel, int listLevel,
                     const QString &marker, bool preserveWhitespace);
    InlineContent collectInline(const XmlNode &node);
    void flushPending(InlineContent &pending);

    DocumentBuilder &m_builder;
    QString m_chapterPart;
};

InlineContent XhtmlRenderer::collectInline(const XmlNode &node)
{
    InlineContent content;
    InlineStyle style;
    for (const auto &child : node.children) {
        renderInlineNode(*child, style, content);
    }
    return content;
}

void XhtmlRenderer::renderInlineNode(const XmlNode &node, InlineStyle &style,
                                     InlineContent &content)
{
    if (node.isText()) {
        appendRun(content, node.text, style);
        return;
    }
    const QString &name = node.name;
    if (isSkippedElement(name)) {
        return;
    }
    if (name == QLatin1String("br")) {
        appendRun(content, QStringLiteral("\n"), style);
        return;
    }
    if (name == QLatin1String("img")) {
        const QString source = xmlAttribute(node.attributes, QStringLiteral("src"));
        if (source.isEmpty()) {
            return;
        }
        ImageData image;
        const QString decoded = percentDecode(stripQueryAndFragment(source));
        image.sourceReference = (isExternalReference(decoded) || decoded.startsWith(QLatin1String("data:")))
            ? source
            : OfficePackage::resolvePart(m_chapterPart, decoded);
        image.mimeType = OfficePackage::mimeTypeForPart(image.sourceReference);
        image.altText = xmlAttribute(node.attributes, QStringLiteral("alt"));
        content.images.append(image);
        return;
    }
    if (name == QLatin1String("a")) {
        const QString href = xmlAttribute(node.attributes, QStringLiteral("href"));
        const qsizetype textStart = content.text.size();
        for (const auto &child : node.children) {
            renderInlineNode(*child, style, content);
        }
        if (!href.isEmpty()) {
            LinkData link;
            link.uri = href;
            link.label = content.text.mid(textStart).trimmed();
            content.links.append(link);
        }
        return;
    }
    if (name == QLatin1String("b") || name == QLatin1String("strong")) {
        ++style.bold;
        for (const auto &child : node.children) {
            renderInlineNode(*child, style, content);
        }
        --style.bold;
        return;
    }
    if (name == QLatin1String("i") || name == QLatin1String("em")) {
        ++style.italic;
        for (const auto &child : node.children) {
            renderInlineNode(*child, style, content);
        }
        --style.italic;
        return;
    }
    if (name == QLatin1String("u")) {
        ++style.underline;
        for (const auto &child : node.children) {
            renderInlineNode(*child, style, content);
        }
        --style.underline;
        return;
    }
    if (name == QLatin1String("code") || name == QLatin1String("kbd")
        || name == QLatin1String("samp") || name == QLatin1String("tt")) {
        ++style.code;
        for (const auto &child : node.children) {
            renderInlineNode(*child, style, content);
        }
        --style.code;
        return;
    }
    if (isFlowBlock(name)) {
        return;
    }
    for (const auto &child : node.children) {
        renderInlineNode(*child, style, content);
    }
}

void XhtmlRenderer::collectText(const XmlNode &node, InlineStyle &style,
                                InlineContent &content)
{
    if (node.isText()) {
        appendRun(content, node.text, style);
        return;
    }
    const QString &name = node.name;
    if (isSkippedElement(name)) {
        return;
    }
    if (name == QLatin1String("br")) {
        appendRun(content, QStringLiteral("\n"), style);
        return;
    }
    if (name == QLatin1String("img")) {
        const QString source = xmlAttribute(node.attributes, QStringLiteral("src"));
        if (!source.isEmpty()) {
            ImageData image;
            const QString decoded = percentDecode(stripQueryAndFragment(source));
            image.sourceReference = isExternalReference(decoded)
                ? source
                : OfficePackage::resolvePart(m_chapterPart, decoded);
            image.mimeType = OfficePackage::mimeTypeForPart(image.sourceReference);
            image.altText = xmlAttribute(node.attributes, QStringLiteral("alt"));
            content.images.append(image);
        }
        return;
    }
    int delta = 0;
    int *counter = nullptr;
    if (name == QLatin1String("b") || name == QLatin1String("strong")) {
        counter = &style.bold;
    } else if (name == QLatin1String("i") || name == QLatin1String("em")) {
        counter = &style.italic;
    } else if (name == QLatin1String("u")) {
        counter = &style.underline;
    } else if (name == QLatin1String("code") || name == QLatin1String("kbd")
               || name == QLatin1String("samp") || name == QLatin1String("tt")) {
        counter = &style.code;
    }
    if (counter != nullptr) {
        delta = 1;
        ++*counter;
    }
    for (const auto &child : node.children) {
        collectText(*child, style, content);
    }
    if (counter != nullptr && delta > 0) {
        --*counter;
    }
}

void XhtmlRenderer::emitContent(InlineContent content, BlockType type, int headingLevel,
                                int listLevel, const QString &marker, bool preserveWhitespace)
{
    if (!preserveWhitespace) {
        trimInline(content);
    } else {
        QString text;
        for (const TextSpan &span : content.spans) {
            text += span.text;
        }
        content.text = text;
    }
    if (!content.text.isEmpty()) {
        Block block;
        block.type = type;
        block.text = content.text;
        block.headingLevel = headingLevel;
        block.listLevel = listLevel;
        block.spans = content.spans;
        if (type == BlockType::List) {
            ListItem item;
            item.level = listLevel;
            item.marker = marker;
            item.spans = content.spans;
            block.listItems.append(item);
        }
        m_builder.addBlock(std::move(block));
    }
    for (const ImageData &image : content.images) {
        m_builder.addImage(image);
    }
    for (const LinkData &link : content.links) {
        m_builder.addLink(link.uri, link.label);
    }
}

void XhtmlRenderer::flushPending(InlineContent &pending)
{
    emitContent(pending, BlockType::Paragraph, 0, 0, {}, false);
    pending = InlineContent{};
}

void XhtmlRenderer::renderFlow(const XmlNode &container, int listLevel, bool inPre)
{
    InlineContent pending;
    InlineStyle style;
    for (const auto &child : container.children) {
        if (child->isText()) {
            appendRun(pending, child->text, style);
            continue;
        }
        const QString &name = child->name;
        if (isSkippedElement(name)) {
            continue;
        }
        if (isFlowBlock(name)) {
            flushPending(pending);
            handleBlock(*child, listLevel, inPre || name == QLatin1String("pre"));
        } else {
            renderInlineNode(*child, style, pending);
        }
    }
    flushPending(pending);
}

void XhtmlRenderer::handleBlock(const XmlNode &node, int listLevel, bool inPre)
{
    const QString &name = node.name;
    if (name.size() == 2 && name.at(0) == QLatin1Char('h') && name.at(1).isDigit()) {
        emitContent(collectInline(node), BlockType::Heading, name.at(1).digitValue(), 0, {},
                    false);
        return;
    }
    if (name == QLatin1String("p")) {
        emitContent(collectInline(node), BlockType::Paragraph, 0, 0, {}, false);
        return;
    }
    if (name == QLatin1String("pre")) {
        InlineStyle style;
        style.code = 1;
        InlineContent content;
        for (const auto &child : node.children) {
            collectText(*child, style, content);
        }
        emitContent(std::move(content), BlockType::Paragraph, 0, 0, {}, true);
        return;
    }
    if (name == QLatin1String("blockquote")) {
        renderFlow(node, listLevel, inPre);
        return;
    }
    if (name == QLatin1String("ul") || name == QLatin1String("ol")) {
        handleList(node, listLevel, name == QLatin1String("ol"));
        return;
    }
    if (name == QLatin1String("table")) {
        handleTable(node);
        return;
    }
    if (name == QLatin1String("hr")) {
        Block block;
        block.type = BlockType::Separator;
        m_builder.addBlock(std::move(block));
        return;
    }
    if (name == QLatin1String("figcaption")) {
        emitContent(collectInline(node), BlockType::Caption, 0, 0, {}, false);
        return;
    }
    if (name == QLatin1String("li")) {
        renderListItem(node, listLevel, QStringLiteral("-"));
        return;
    }
    if (name == QLatin1String("dt")) {
        emitContent(collectInline(node), BlockType::Paragraph, 0, 0, {}, false);
        return;
    }
    if (name == QLatin1String("dd")) {
        emitContent(collectInline(node), BlockType::Paragraph, 0, 0, {}, false);
        return;
    }
    renderFlow(node, listLevel, inPre);
}

void XhtmlRenderer::handleList(const XmlNode &node, int level, bool ordered)
{
    int counter = 1;
    for (const auto &child : node.children) {
        if (child->isText()) {
            continue;
        }
        if (child->name == QLatin1String("li")) {
            const QString marker = ordered ? QString::number(counter++) + QLatin1Char('.')
                                           : QStringLiteral("-");
            renderListItem(*child, level, marker);
        } else if (child->name == QLatin1String("ul") || child->name == QLatin1String("ol")) {
            handleList(*child, level + 1, child->name == QLatin1String("ol"));
        }
    }
}

void XhtmlRenderer::renderListItem(const XmlNode &item, int level, const QString &marker)
{
    InlineContent pending;
    InlineStyle style;
    auto flush = [&] {
        emitContent(pending, BlockType::List, 0, level, marker, false);
        pending = InlineContent{};
    };
    for (const auto &child : item.children) {
        if (child->isText()) {
            appendRun(pending, child->text, style);
            continue;
        }
        const QString &name = child->name;
        if (isSkippedElement(name)) {
            continue;
        }
        if (name == QLatin1String("ul") || name == QLatin1String("ol")) {
            flush();
            handleList(*child, level + 1, name == QLatin1String("ol"));
        } else if (isFlowBlock(name)) {
            flush();
            handleBlock(*child, level, false);
        } else {
            renderInlineNode(*child, style, pending);
        }
    }
    flush();
}

void XhtmlRenderer::handleTable(const XmlNode &node)
{
    TableData table;
    int row = 0;
    int maximumColumns = 0;
    std::function<void(const XmlNode &)> walk = [&](const XmlNode &parent) {
        for (const auto &child : parent.children) {
            if (child->isText()) {
                continue;
            }
            const QString &name = child->name;
            if (name == QLatin1String("caption")) {
                InlineContent caption = collectInline(*child);
                trimInline(caption);
                table.caption = caption.text;
            } else if (name == QLatin1String("tr")) {
                int column = 0;
                for (const auto &cellNode : child->children) {
                    if (cellNode->isText()) {
                        continue;
                    }
                    if (cellNode->name != QLatin1String("td")
                        && cellNode->name != QLatin1String("th")) {
                        continue;
                    }
                    InlineContent content;
                    InlineStyle style;
                    for (const auto &cellChild : cellNode->children) {
                        collectText(*cellChild, style, content);
                    }
                    TableCell cell;
                    cell.row = row;
                    cell.column = column;
                    cell.header = cellNode->name == QLatin1String("th");
                    cell.text = content.text.simplified();
                    cell.rowSpan = qMax(
                        1, xmlAttribute(cellNode->attributes, QStringLiteral("rowspan")).toInt());
                    cell.columnSpan = qMax(
                        1, xmlAttribute(cellNode->attributes, QStringLiteral("colspan")).toInt());
                    table.cells.append(cell);
                    column += cell.columnSpan;
                }
                maximumColumns = qMax(maximumColumns, column);
                ++row;
            } else if (name == QLatin1String("thead") || name == QLatin1String("tbody")
                       || name == QLatin1String("tfoot")) {
                walk(*child);
            }
        }
    };
    walk(node);
    table.rows = row;
    table.columns = maximumColumns;
    m_builder.addTable(std::move(table));
}

// --- Outline ---------------------------------------------------------------

OutlineItem makeOutlineItem(QString title, int pageIndex)
{
    OutlineItem item;
    item.title = std::move(title);
    item.pageIndex = pageIndex;
    return item;
}

OutlineItem readNavPoint(const XmlNode &node, const QString &ncxPart,
                         const QHash<QString, int> &partToPage,
                         const QHash<QString, int> &anchors)
{
    OutlineItem item;
    for (const auto &child : node.children) {
        if (child->isText()) {
            continue;
        }
        if (child->name == QLatin1String("navLabel")) {
            if (const XmlNode *text = findElement(*child, QStringLiteral("text"))) {
                item.title = nodeText(*text).simplified();
            }
        } else if (child->name == QLatin1String("content")) {
            item.pageIndex = resolveTarget(
                xmlAttribute(child->attributes, QStringLiteral("src")), ncxPart, partToPage,
                anchors);
        } else if (child->name == QLatin1String("navPoint")) {
            item.children.push_back(readNavPoint(*child, ncxPart, partToPage, anchors));
        }
    }
    return item;
}

std::vector<OutlineItem> parseNcx(const XmlNode &root, const QString &ncxPart,
                                  const QHash<QString, int> &partToPage,
                                  const QHash<QString, int> &anchors)
{
    std::vector<OutlineItem> items;
    const XmlNode *navMap = findElement(root, QStringLiteral("navMap"));
    if (navMap == nullptr) {
        return items;
    }
    for (const auto &child : navMap->children) {
        if (child->isText() || child->name != QLatin1String("navPoint")) {
            continue;
        }
        items.push_back(readNavPoint(*child, ncxPart, partToPage, anchors));
    }
    return items;
}

std::vector<OutlineItem> parseNavList(const XmlNode &list, const QString &navPart,
                                     const QHash<QString, int> &partToPage,
                                     const QHash<QString, int> &anchors)
{
    std::vector<OutlineItem> items;
    for (const auto &child : list.children) {
        if (child->isText() || child->name != QLatin1String("li")) {
            continue;
        }
        const XmlNode *anchor = nullptr;
        const XmlNode *label = nullptr;
        const XmlNode *nested = nullptr;
        for (const auto &entry : child->children) {
            if (entry->isText()) {
                continue;
            }
            if (entry->name == QLatin1String("a") && anchor == nullptr) {
                anchor = entry.get();
            } else if (entry->name == QLatin1String("span") && label == nullptr) {
                label = entry.get();
            } else if (entry->name == QLatin1String("ol") && nested == nullptr) {
                nested = entry.get();
            }
        }
        OutlineItem item;
        const XmlNode *titleNode = anchor != nullptr ? anchor : label;
        if (titleNode != nullptr) {
            item.title = nodeText(*titleNode).simplified();
        }
        if (anchor != nullptr) {
            item.pageIndex = resolveTarget(
                xmlAttribute(anchor->attributes, QStringLiteral("href")), navPart, partToPage,
                anchors);
        }
        if (nested != nullptr) {
            item.children = parseNavList(*nested, navPart, partToPage, anchors);
        }
        if (!item.title.isEmpty() || item.pageIndex >= 0) {
            items.push_back(std::move(item));
        }
    }
    return items;
}

void collectNavs(const XmlNode &node, std::vector<const XmlNode *> &toc,
                 std::vector<const XmlNode *> &landmarks)
{
    for (const auto &child : node.children) {
        if (child->isText()) {
            continue;
        }
        if (child->name == QLatin1String("nav")) {
            const QString type = xmlAttribute(child->attributes, QStringLiteral("type"));
            if (type == QLatin1String("toc")) {
                toc.push_back(child.get());
            } else if (type == QLatin1String("landmarks")) {
                landmarks.push_back(child.get());
            }
        }
        collectNavs(*child, toc, landmarks);
    }
}

std::vector<OutlineItem> parseNavDocument(const XmlNode &root, const QString &navPart,
                                         const QHash<QString, int> &partToPage,
                                         const QHash<QString, int> &anchors,
                                         std::vector<OutlineItem> &landmarks)
{
    std::vector<const XmlNode *> tocNavs;
    std::vector<const XmlNode *> landmarkNavs;
    collectNavs(root, tocNavs, landmarkNavs);

    std::vector<OutlineItem> toc;
    for (const XmlNode *nav : tocNavs) {
        if (const XmlNode *list = findElement(*nav, QStringLiteral("ol"))) {
            std::vector<OutlineItem> parsed = parseNavList(*list, navPart, partToPage, anchors);
            toc.insert(toc.end(), std::make_move_iterator(parsed.begin()),
                       std::make_move_iterator(parsed.end()));
        }
    }
    for (const XmlNode *nav : landmarkNavs) {
        if (const XmlNode *list = findElement(*nav, QStringLiteral("ol"))) {
            std::vector<OutlineItem> parsed = parseNavList(*list, navPart, partToPage, anchors);
            landmarks.insert(landmarks.end(), std::make_move_iterator(parsed.begin()),
                             std::make_move_iterator(parsed.end()));
        }
    }
    return toc;
}

void collectAnchors(const XmlNode &node, const QString &part, int pageIndex,
                    QHash<QString, int> &anchors)
{
    if (node.isText()) {
        return;
    }
    const QString id = xmlAttribute(node.attributes, QStringLiteral("id"));
    if (!id.isEmpty()) {
        anchors.insert(part + QLatin1Char('#') + id, pageIndex);
    }
    if (node.name == QLatin1String("a")) {
        const QString name = xmlAttribute(node.attributes, QStringLiteral("name"));
        if (!name.isEmpty()) {
            anchors.insert(part + QLatin1Char('#') + name, pageIndex);
        }
    }
    for (const auto &child : node.children) {
        collectAnchors(*child, part, pageIndex, anchors);
    }
}

} // namespace

AdapterCapabilities EpubAdapter::capabilities() const
{
    AdapterCapabilities capabilities;
    capabilities.canReadStructure = true;
    capabilities.canExtractText = true;
    capabilities.canExtractImages = true;
    capabilities.canInspectAccessibility = true;
    capabilities.notes << QStringLiteral("Spine order defines reading order; each spine item becomes a page.");
    capabilities.notes << QStringLiteral("Scripts, styles, and embedded media are never executed or included.");
    capabilities.notes << QStringLiteral("NCX and EPUB 3 nav documents populate the outline.");
    return capabilities;
}

Result<Document> EpubAdapter::load(const QString &path, const LoadOptions &options) const
{
    Q_UNUSED(options);
    const Result<OfficePackage> package = OfficePackage::open(path);
    if (!package) {
        return std::unexpected(package.error());
    }

    QString opfPath;
    OpfPackage opf;
    bool haveOpf = false;
    for (const QString &rootfile : readContainerRootfiles(*package)) {
        const QString candidate = percentDecode(rootfile);
        if (!package->hasPart(candidate)) {
            continue;
        }
        const Result<OpfPackage> loaded = readOpf(*package, candidate);
        if (loaded) {
            opfPath = candidate;
            opf = std::move(*loaded);
            haveOpf = true;
            break;
        }
    }
    if (!haveOpf) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The EPUB package has no readable OPF container"));
    }

    DocumentBuilder builder(path, QStringLiteral("epub"), id());
    builder.setMimeType(QStringLiteral("application/epub+zip"));
    builder.metadata().title = opf.title;
    builder.metadata().author = opf.creator;
    builder.metadata().language = opf.language;

    QHash<QString, int> partToPage;
    QHash<QString, int> anchors;
    QVector<QString> pageParts;
    int pageIndex = 0;

    for (const QString &idref : opf.spine) {
        const auto item = opf.manifest.constFind(idref);
        if (item == opf.manifest.constEnd()) {
            continue;
        }
        const QString part =
            OfficePackage::resolvePart(opfPath, percentDecode(stripQueryAndFragment(item->href)));
        if (!isContentDocument(item->mediaType, part) || !package->hasPart(part)) {
            continue;
        }
        const Result<QByteArray> data = package->readPart(part);
        if (!data) {
            continue;
        }
        builder.startPage();
        const std::unique_ptr<XmlNode> tree = parseXmlTree(*data, true);
        collectAnchors(*tree, part, pageIndex, anchors);
        XhtmlRenderer renderer(builder, part);
        renderer.render(*tree);
        partToPage.insert(part, pageIndex);
        pageParts.append(part);
        ++pageIndex;
    }

    Document document = builder.finish();

    for (int index = 0; index < document.pages.size() && index < pageParts.size(); ++index) {
        for (Block &block : document.pages[index].blocks) {
            if (block.type != BlockType::Link) {
                continue;
            }
            block.link.targetPage =
                resolveTarget(block.link.uri, pageParts.at(index), partToPage, anchors);
        }
    }

    std::vector<OutlineItem> ncxItems;
    std::vector<OutlineItem> navItems;
    std::vector<OutlineItem> landmarkItems;

    QString navPart;
    for (auto it = opf.manifest.cbegin(); it != opf.manifest.cend(); ++it) {
        if (it->properties.split(QLatin1Char(' '), Qt::SkipEmptyParts)
                .contains(QStringLiteral("nav"))) {
            navPart = OfficePackage::resolvePart(
                opfPath, percentDecode(stripQueryAndFragment(it->href)));
            break;
        }
    }
    if (!navPart.isEmpty() && package->hasPart(navPart)) {
        const Result<QByteArray> data = package->readPart(navPart);
        if (data) {
            const std::unique_ptr<XmlNode> tree = parseXmlTree(*data, true);
            navItems = parseNavDocument(*tree, navPart, partToPage, anchors, landmarkItems);
        }
    }

    QString ncxPart;
    if (!opf.spineToc.isEmpty()) {
        if (const auto item = opf.manifest.constFind(opf.spineToc);
            item != opf.manifest.constEnd()) {
            ncxPart = OfficePackage::resolvePart(
                opfPath, percentDecode(stripQueryAndFragment(item->href)));
        }
    }
    if (ncxPart.isEmpty()) {
        for (auto it = opf.manifest.cbegin(); it != opf.manifest.cend(); ++it) {
            if (it->mediaType.contains(QLatin1String("dtbncx"))) {
                ncxPart = OfficePackage::resolvePart(
                    opfPath, percentDecode(stripQueryAndFragment(it->href)));
                break;
            }
        }
    }
    if (!ncxPart.isEmpty() && package->hasPart(ncxPart)) {
        const Result<QByteArray> data = package->readPart(ncxPart);
        if (data) {
            const std::unique_ptr<XmlNode> tree = parseXmlTree(*data, true);
            ncxItems = parseNcx(*tree, ncxPart, partToPage, anchors);
        }
    }

    if (landmarkItems.empty()) {
        for (const GuideReference &reference : opf.guide) {
            const QString title =
                reference.title.isEmpty() ? reference.type : reference.title;
            landmarkItems.push_back(makeOutlineItem(
                title, resolveTarget(reference.href, opfPath, partToPage, anchors)));
        }
    }

    std::vector<OutlineItem> outline = !navItems.empty() ? std::move(navItems)
                                                         : std::move(ncxItems);
    if (!landmarkItems.empty()) {
        if (outline.empty()) {
            outline = std::move(landmarkItems);
        } else {
            OutlineItem group;
            group.title = QStringLiteral("Landmarks");
            group.pageIndex = -1;
            group.children = std::move(landmarkItems);
            outline.push_back(std::move(group));
        }
    }
    document.outline = std::move(outline);

    return document;
}

} // namespace averunie
