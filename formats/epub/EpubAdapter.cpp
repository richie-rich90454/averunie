#include "EpubAdapter.h"

#include <QHash>

#include "formats/office/OfficePackage.h"

namespace averunie {
namespace {

struct ManifestItem
{
    QString href;
    QString mediaType;
};

struct OpfPackage
{
    QString title;
    QString creator;
    QString language;
    QHash<QString, ManifestItem> manifest;
    QStringList spine;
};

QString readContainerRootfile(const OfficePackage &package)
{
    if (!package.hasPart(QStringLiteral("META-INF/container.xml"))) {
        return {};
    }
    const Result<QByteArray> data = package.readPart(QStringLiteral("META-INF/container.xml"));
    if (!data) {
        return {};
    }
    XmlLimits limits;
    limits.allowDocumentType = true;
    SecureXmlReader reader(*data, limits);
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (xml.isStartElement() && xml.name() == QLatin1String("rootfile")) {
            return xmlAttribute(xml.attributes(), QStringLiteral("full-path"));
        }
    }
    return {};
}

Result<OpfPackage> readOpf(const OfficePackage &package, const QString &opfPath)
{
    OpfPackage opf;
    const Result<QByteArray> data = package.readPart(opfPath);
    if (!data) {
        return std::unexpected(data.error());
    }
    XmlLimits limits;
    limits.allowDocumentType = true;
    SecureXmlReader reader(*data, limits);
    bool inManifest = false;
    bool inSpine = false;
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (xml.isStartElement()) {
            const QString name = xml.name().toString();
            if (name == QLatin1String("manifest")) {
                inManifest = true;
            } else if (name == QLatin1String("spine")) {
                inSpine = true;
            } else if (name == QLatin1String("item") && inManifest) {
                ManifestItem item;
                item.href = xmlAttribute(xml.attributes(), QStringLiteral("href"));
                item.mediaType = xmlAttribute(xml.attributes(), QStringLiteral("media-type"));
                opf.manifest.insert(xmlAttribute(xml.attributes(), QStringLiteral("id")), item);
            } else if (name == QLatin1String("itemref") && inSpine) {
                opf.spine.append(xmlAttribute(xml.attributes(), QStringLiteral("idref")));
            } else if (name == QLatin1String("title")) {
                opf.title = reader.readElementText();
            } else if (name == QLatin1String("creator")) {
                opf.creator = reader.readElementText();
            } else if (name == QLatin1String("language")) {
                opf.language = reader.readElementText();
            }
        } else if (xml.isEndElement()) {
            if (xml.name() == QLatin1String("manifest")) {
                inManifest = false;
            } else if (xml.name() == QLatin1String("spine")) {
                inSpine = false;
            }
        }
    }
    if (reader.hasError()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Could not read the EPUB package"), reader.errorString());
    }
    return opf;
}

class XhtmlParser
{
public:
    XhtmlParser(DocumentBuilder &builder, QString chapterPart)
        : m_builder(builder)
        , m_chapterPart(std::move(chapterPart))
    {
    }

    void parse(const QByteArray &data);

private:
    void appendText(const QString &text);
    void beginBlock(int headingLevel, bool listItem);
    void endBlock();
    void addImage(const QString &source, const QString &alt);

    DocumentBuilder &m_builder;
    QString m_chapterPart;

    int m_skipDepth = 0;
    int m_listDepth = 0;
    bool m_blockOpen = false;
    int m_headingLevel = 0;
    bool m_listItem = false;
    QString m_text;
    QVector<LinkData> m_links;
    QVector<ImageData> m_images;

    bool m_inLink = false;
    QString m_linkHref;
    QString m_linkText;
};

void XhtmlParser::appendText(const QString &text)
{
    if (m_skipDepth > 0) {
        return;
    }
    if (m_blockOpen) {
        m_text += text;
    }
    if (m_inLink) {
        m_linkText += text;
    }
}

void XhtmlParser::beginBlock(int headingLevel, bool listItem)
{
    m_blockOpen = true;
    m_headingLevel = headingLevel;
    m_listItem = listItem;
    m_text.clear();
    m_links.clear();
    m_images.clear();
}

void XhtmlParser::endBlock()
{
    if (!m_blockOpen) {
        return;
    }
    m_blockOpen = false;
    if (m_headingLevel > 0) {
        m_builder.addParagraph(m_text, BlockType::Heading, m_headingLevel);
    } else if (m_listItem) {
        m_builder.addParagraph(m_text, BlockType::List, 0, qMax(0, m_listDepth - 1));
    } else {
        m_builder.addParagraph(m_text);
    }
    for (const ImageData &image : m_images) {
        m_builder.addImage(image);
    }
    for (const LinkData &link : m_links) {
        m_builder.addLink(link.uri, link.label);
    }
    m_text.clear();
    m_headingLevel = 0;
    m_listItem = false;
    m_links.clear();
    m_images.clear();
}

void XhtmlParser::addImage(const QString &source, const QString &alt)
{
    if (source.isEmpty()) {
        return;
    }
    ImageData image;
    image.sourceReference = (source.contains(QStringLiteral("://")) || source.startsWith(QStringLiteral("data:")))
        ? source
        : OfficePackage::resolvePart(m_chapterPart, source);
    image.mimeType = OfficePackage::mimeTypeForPart(image.sourceReference);
    image.altText = alt;
    if (m_blockOpen) {
        m_images.append(image);
    } else {
        m_builder.addImage(image);
    }
}

void XhtmlParser::parse(const QByteArray &data)
{
    XmlLimits limits;
    limits.allowDocumentType = true;
    limits.allowEntityReferences = true;
    SecureXmlReader reader(data, limits);
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (xml.isStartElement()) {
            const QString name = xml.name().toString();
            const QXmlStreamAttributes attributes = xml.attributes();
            if (name == QLatin1String("script") || name == QLatin1String("style")) {
                ++m_skipDepth;
            } else if (m_skipDepth > 0) {
                continue;
            } else if (name == QLatin1String("h1") || name == QLatin1String("h2")
                       || name == QLatin1String("h3") || name == QLatin1String("h4")
                       || name == QLatin1String("h5") || name == QLatin1String("h6")) {
                beginBlock(name.at(1).digitValue(), false);
            } else if (name == QLatin1String("p") || name == QLatin1String("blockquote")
                       || name == QLatin1String("pre") || name == QLatin1String("td")
                       || name == QLatin1String("th")) {
                beginBlock(0, false);
            } else if (name == QLatin1String("li")) {
                beginBlock(0, true);
            } else if (name == QLatin1String("ul") || name == QLatin1String("ol")) {
                ++m_listDepth;
            } else if (name == QLatin1String("a")) {
                m_inLink = true;
                m_linkHref = xmlAttribute(attributes, QStringLiteral("href"));
                m_linkText.clear();
            } else if (name == QLatin1String("img")) {
                addImage(xmlAttribute(attributes, QStringLiteral("src")),
                         xmlAttribute(attributes, QStringLiteral("alt")));
            } else if (name == QLatin1String("br")) {
                appendText(QStringLiteral("\n"));
            }
        } else if (xml.isEndElement()) {
            const QString name = xml.name().toString();
            if (name == QLatin1String("script") || name == QLatin1String("style")) {
                if (m_skipDepth > 0) {
                    --m_skipDepth;
                }
            } else if (m_skipDepth > 0) {
                continue;
            } else if (name == QLatin1String("h1") || name == QLatin1String("h2")
                       || name == QLatin1String("h3") || name == QLatin1String("h4")
                       || name == QLatin1String("h5") || name == QLatin1String("h6")
                       || name == QLatin1String("p") || name == QLatin1String("blockquote")
                       || name == QLatin1String("pre") || name == QLatin1String("td")
                       || name == QLatin1String("th") || name == QLatin1String("li")) {
                endBlock();
            } else if (name == QLatin1String("ul") || name == QLatin1String("ol")) {
                if (m_listDepth > 0) {
                    --m_listDepth;
                }
            } else if (name == QLatin1String("a")) {
                if (m_inLink && !m_linkHref.isEmpty()) {
                    LinkData link;
                    link.uri = m_linkHref;
                    link.label = m_linkText.trimmed();
                    if (m_blockOpen) {
                        m_links.append(link);
                    } else {
                        m_builder.addLink(link.uri, link.label);
                    }
                }
                m_inLink = false;
                m_linkHref.clear();
                m_linkText.clear();
            }
        } else if (xml.isCharacters()) {
            appendText(xml.text().toString());
        } else if (xml.tokenType() == QXmlStreamReader::EntityReference) {
            appendText(QStringLiteral(" "));
        }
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
    capabilities.notes << QStringLiteral("Scripts and styles are never executed or included.");
    return capabilities;
}

Result<Document> EpubAdapter::load(const QString &path, const LoadOptions &options) const
{
    Q_UNUSED(options);
    const Result<OfficePackage> package = OfficePackage::open(path);
    if (!package) {
        return std::unexpected(package.error());
    }
    const QString opfPath = readContainerRootfile(*package);
    if (opfPath.isEmpty() || !package->hasPart(opfPath)) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The EPUB package has no readable OPF container"));
    }
    const Result<OpfPackage> opf = readOpf(*package, opfPath);
    if (!opf) {
        return std::unexpected(opf.error());
    }

    DocumentBuilder builder(path, QStringLiteral("epub"), id());
    builder.setMimeType(QStringLiteral("application/epub+zip"));
    builder.metadata().title = opf->title;
    builder.metadata().author = opf->creator;
    builder.metadata().language = opf->language;

    for (const QString &idref : opf->spine) {
        const auto item = opf->manifest.constFind(idref);
        if (item == opf->manifest.constEnd()) {
            continue;
        }
        const QString part = OfficePackage::resolvePart(opfPath, item->href);
        const bool contentDocument = item->mediaType.contains(QLatin1String("xhtml"))
            || item->mediaType.contains(QLatin1String("html"))
            || part.endsWith(QLatin1String(".xhtml")) || part.endsWith(QLatin1String(".html"));
        if (!contentDocument || !package->hasPart(part)) {
            continue;
        }
        const Result<QByteArray> data = package->readPart(part);
        if (!data) {
            return std::unexpected(data.error());
        }
        builder.startPage();
        XhtmlParser parser(builder, part);
        parser.parse(*data);
    }
    return builder.finish();
}

} // namespace averunie
