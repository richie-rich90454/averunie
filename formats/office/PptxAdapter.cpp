#include "PptxAdapter.h"

#include <QHash>
#include <QStringList>

#include "formats/office/OfficePackage.h"

namespace averunie {
namespace {

struct PresentationInfo
{
    QVector<QString> slides;
    QSizeF slideSize{720.0, 540.0};
};

PresentationInfo readPresentation(const OfficePackage &package,
                                  const QHash<QString, Relationship> &relationships)
{
    PresentationInfo info;
    const Result<QByteArray> data = package.readPart(QStringLiteral("ppt/presentation.xml"));
    if (!data) {
        return info;
    }
    SecureXmlReader reader(*data);
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (!xml.isStartElement()) {
            continue;
        }
        const QString name = xml.name().toString();
        if (name == QLatin1String("sldId")) {
            const QString relationshipId =
                xmlAttribute(xml.attributes(), QStringLiteral("id"), QStringLiteral("r"));
            const auto relationship = relationships.constFind(relationshipId);
            if (relationship != relationships.constEnd()) {
                info.slides.append(relationship->target);
            }
        } else if (name == QLatin1String("sldSz")) {
            bool okWidth = false;
            bool okHeight = false;
            const double width = xmlAttribute(xml.attributes(), QStringLiteral("cx")).toDouble(&okWidth);
            const double height = xmlAttribute(xml.attributes(), QStringLiteral("cy")).toDouble(&okHeight);
            if (okWidth && okHeight && width > 0 && height > 0) {
                info.slideSize = QSizeF(width / 12700.0, height / 12700.0);
            }
        }
    }
    return info;
}

QStringList readNotesText(const OfficePackage &package, const QString &part)
{
    QStringList paragraphs;
    if (!package.hasPart(part)) {
        return paragraphs;
    }
    const Result<QByteArray> data = package.readPart(part);
    if (!data) {
        return paragraphs;
    }
    SecureXmlReader reader(*data);
    bool inParagraph = false;
    QString text;
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (xml.isStartElement()) {
            const QString name = xml.name().toString();
            if (name == QLatin1String("p")) {
                inParagraph = true;
                text.clear();
            } else if (name == QLatin1String("t") && inParagraph) {
                text += reader.readElementText();
            }
        } else if (xml.isEndElement() && xml.name() == QLatin1String("p") && inParagraph) {
            const QString trimmed = text.trimmed();
            if (!trimmed.isEmpty()) {
                paragraphs.append(trimmed);
            }
            inParagraph = false;
        }
    }
    return paragraphs;
}

class SlideParser
{
public:
    SlideParser(DocumentBuilder &builder, QHash<QString, Relationship> relationships)
        : m_builder(builder)
        , m_relationships(std::move(relationships))
    {
    }

    void parse(const QByteArray &data);

private:
    DocumentBuilder &m_builder;
    QHash<QString, Relationship> m_relationships;

    int m_shapeDepth = 0;
    bool m_shapeIsTitle = false;
    bool m_titleUsed = false;
    bool m_inParagraph = false;
    QString m_paragraphText;

    bool m_inPicture = false;
    QString m_pictureRelationship;
    QString m_pictureAlt;
};

void SlideParser::parse(const QByteArray &data)
{
    SecureXmlReader reader(data);
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (xml.isStartElement()) {
            const QString name = xml.name().toString();
            if (name == QLatin1String("sp")) {
                ++m_shapeDepth;
                m_shapeIsTitle = false;
            } else if (name == QLatin1String("ph")) {
                const QString type = xmlAttribute(xml.attributes(), QStringLiteral("type"));
                if (type == QLatin1String("title") || type == QLatin1String("ctrTitle")) {
                    m_shapeIsTitle = true;
                }
            } else if (name == QLatin1String("p")) {
                m_inParagraph = true;
                m_paragraphText.clear();
            } else if (name == QLatin1String("t") && m_inParagraph) {
                m_paragraphText += reader.readElementText();
            } else if (name == QLatin1String("pic")) {
                m_inPicture = true;
                m_pictureRelationship.clear();
                m_pictureAlt.clear();
            } else if (name == QLatin1String("cNvPr") && m_inPicture) {
                const QString description = xmlAttribute(xml.attributes(), QStringLiteral("descr"));
                if (!description.isEmpty()) {
                    m_pictureAlt = description;
                }
            } else if (name == QLatin1String("blip") && m_inPicture) {
                m_pictureRelationship =
                    xmlAttribute(xml.attributes(), QStringLiteral("embed"), QStringLiteral("r"));
            }
        } else if (xml.isEndElement()) {
            const QString name = xml.name().toString();
            if (name == QLatin1String("p") && m_inParagraph) {
                const QString text = m_paragraphText.trimmed();
                if (!text.isEmpty()) {
                    if (m_shapeIsTitle && !m_titleUsed) {
                        m_builder.addParagraph(text, BlockType::Heading, 1);
                        m_titleUsed = true;
                    } else {
                        m_builder.addParagraph(text);
                    }
                }
                m_inParagraph = false;
            } else if (name == QLatin1String("sp")) {
                if (m_shapeDepth > 0) {
                    --m_shapeDepth;
                }
                m_shapeIsTitle = false;
            } else if (name == QLatin1String("pic")) {
                const auto relationship = m_relationships.constFind(m_pictureRelationship);
                if (relationship != m_relationships.constEnd()) {
                    ImageData image;
                    image.sourceReference = relationship->target;
                    image.mimeType = OfficePackage::mimeTypeForPart(relationship->target);
                    image.altText = m_pictureAlt;
                    m_builder.addImage(image);
                }
                m_inPicture = false;
            }
        }
    }
}

} // namespace

AdapterCapabilities PptxAdapter::capabilities() const
{
    AdapterCapabilities capabilities;
    capabilities.canReadStructure = true;
    capabilities.canExtractText = true;
    capabilities.canExtractImages = true;
    capabilities.canInspectAccessibility = true;
    capabilities.notes << QStringLiteral("Each slide becomes a page; titles and text boxes keep their order.");
    capabilities.notes << QStringLiteral("Images are reported as package references, not rendered.");
    return capabilities;
}

Result<Document> PptxAdapter::load(const QString &path, const LoadOptions &options) const
{
    Q_UNUSED(options);
    const Result<OfficePackage> package = OfficePackage::open(path);
    if (!package) {
        return std::unexpected(package.error());
    }
    if (!package->hasPart(QStringLiteral("[Content_Types].xml"))) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The package is missing [Content_Types].xml"));
    }
    if (auto status = package->validateXmlParts(); !status) {
        return std::unexpected(status.error());
    }
    DocumentBuilder builder(path, QStringLiteral("pptx"), id());
    builder.setMimeType(QStringLiteral("application/vnd.openxmlformats-officedocument.presentationml.presentation"));
    readCoreProperties(*package, builder.metadata());

    QString presentationPart = QStringLiteral("ppt/presentation.xml");
    const Result<QHash<QString, Relationship>> rootRelationships = package->readRelationships(QString());
    if (!rootRelationships) {
        return std::unexpected(rootRelationships.error());
    }
    for (const Relationship &relationship : *rootRelationships) {
        if (!relationship.external && relationship.type.endsWith(QStringLiteral("/officeDocument"))) {
            presentationPart = relationship.target;
            break;
        }
    }
    if (!package->hasPart(presentationPart)) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The presentation package has no main part"), presentationPart);
    }
    const Result<QHash<QString, Relationship>> presentationRelationships =
        package->readRelationships(presentationPart);
    if (!presentationRelationships) {
        return std::unexpected(presentationRelationships.error());
    }
    const PresentationInfo info = readPresentation(*package, *presentationRelationships);

    for (const QString &slidePart : info.slides) {
        builder.startPage(info.slideSize);
        if (!package->hasPart(slidePart)) {
            continue;
        }
        const Result<QByteArray> slideData = package->readPart(slidePart);
        if (!slideData) {
            return std::unexpected(slideData.error());
        }
        const Result<QHash<QString, Relationship>> slideRelationships =
            package->readRelationships(slidePart);
        if (!slideRelationships) {
            return std::unexpected(slideRelationships.error());
        }
        SlideParser parser(builder, *slideRelationships);
        parser.parse(*slideData);

        for (const Relationship &relationship : *slideRelationships) {
            if (!relationship.external && relationship.type.endsWith(QStringLiteral("/notesSlide"))) {
                const QStringList notes = readNotesText(*package, relationship.target);
                if (!notes.isEmpty()) {
                    builder.addParagraph(QStringLiteral("Speaker notes"), BlockType::Heading, 2);
                    for (const QString &note : notes) {
                        builder.addParagraph(note);
                    }
                }
            }
        }
    }
    return builder.finish();
}

} // namespace averunie

