#include "XlsxAdapter.h"

#include <QHash>
#include <QMap>

#include "formats/office/OfficePackage.h"

namespace averunie {
namespace {

struct SheetRef
{
    QString name;
    QString part;
    bool hidden = false;
};

struct CellValue
{
    QString text;
    QString formula;
};

struct CellPosition
{
    int row = 0;
    int column = 0;
};

bool parseCellReference(const QString &reference, CellPosition &position)
{
    QString cleaned = reference;
    cleaned.remove(QLatin1Char('$'));
    qsizetype index = 0;
    int column = 0;
    while (index < cleaned.size() && cleaned.at(index).isLetter()) {
        column = column * 26 + (cleaned.at(index).toUpper().unicode() - u'A' + 1);
        ++index;
    }
    if (index == 0 || index >= cleaned.size()) {
        return false;
    }
    bool ok = false;
    const int row = cleaned.mid(index).toInt(&ok);
    if (!ok || row <= 0) {
        return false;
    }
    position.row = row - 1;
    position.column = column - 1;
    return true;
}

QStringList readSharedStrings(const OfficePackage &package)
{
    QStringList strings;
    if (!package.hasPart(QStringLiteral("xl/sharedStrings.xml"))) {
        return strings;
    }
    const Result<QByteArray> data = package.readPart(QStringLiteral("xl/sharedStrings.xml"));
    if (!data) {
        return strings;
    }
    SecureXmlReader reader(*data);
    QString current;
    bool inItem = false;
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (xml.isStartElement()) {
            const QString name = xml.name().toString();
            if (name == QLatin1String("si")) {
                inItem = true;
                current.clear();
            } else if (name == QLatin1String("t") && inItem) {
                current += reader.readElementText();
            }
        } else if (xml.isEndElement() && xml.name() == QLatin1String("si")) {
            strings.append(current);
            inItem = false;
        }
    }
    return strings;
}

Result<QVector<SheetRef>> readSheets(const OfficePackage &package,
                                    const QHash<QString, Relationship> &relationships)
{
    QVector<SheetRef> sheets;
    const Result<QByteArray> data = package.readPart(QStringLiteral("xl/workbook.xml"));
    if (!data) {
        return std::unexpected(data.error());
    }
    SecureXmlReader reader(*data);
    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (!xml.isStartElement() || xml.name() != QLatin1String("sheet")) {
            continue;
        }
        SheetRef sheet;
        sheet.name = xmlAttribute(xml.attributes(), QStringLiteral("name"));
        sheet.hidden = xmlAttribute(xml.attributes(), QStringLiteral("state")) == QLatin1String("hidden");
        const QString relationshipId = xmlAttribute(xml.attributes(), QStringLiteral("id"), QStringLiteral("r"));
        const auto relationship = relationships.constFind(relationshipId);
        if (relationship != relationships.constEnd()) {
            sheet.part = relationship->target;
        }
        sheets.append(sheet);
    }
    return sheets;
}

QString composeCellText(const CellValue &value)
{
    if (value.formula.isEmpty()) {
        return value.text;
    }
    if (value.text.isEmpty()) {
        return QStringLiteral("=") + value.formula;
    }
    return value.text + QStringLiteral(" [=") + value.formula + QLatin1Char(']');
}

Result<TableData> readSheetTable(const OfficePackage &package, const QString &part,
                                 const QStringList &sharedStrings)
{
    const Result<QByteArray> data = package.readPart(part);
    if (!data) {
        return std::unexpected(data.error());
    }
    QMap<int, QMap<int, CellValue>> grid;
    QVector<QString> mergedRanges;

    SecureXmlReader reader(*data);
    int currentRow = -1;
    int currentColumn = -1;
    bool inCell = false;
    bool inInlineString = false;
    QString cellType;
    QString cellValue;
    QString cellFormula;
    QString inlineText;

    while (reader.readNext()) {
        const QXmlStreamReader &xml = reader.stream();
        if (xml.isStartElement()) {
            const QString name = xml.name().toString();
            if (name == QLatin1String("row")) {
                bool ok = false;
                const int row = xmlAttribute(xml.attributes(), QStringLiteral("r")).toInt(&ok);
                currentRow = ok ? row - 1 : currentRow + 1;
                currentColumn = -1;
            } else if (name == QLatin1String("c")) {
                CellPosition position;
                if (parseCellReference(xmlAttribute(xml.attributes(), QStringLiteral("r")), position)) {
                    currentRow = position.row;
                    currentColumn = position.column;
                } else {
                    ++currentColumn;
                }
                inCell = true;
                cellType = xmlAttribute(xml.attributes(), QStringLiteral("t"));
                cellValue.clear();
                cellFormula.clear();
                inlineText.clear();
            } else if (name == QLatin1String("v") && inCell) {
                cellValue = reader.readElementText();
            } else if (name == QLatin1String("f") && inCell) {
                cellFormula = reader.readElementText();
            } else if (name == QLatin1String("is") && inCell) {
                inInlineString = true;
            } else if (name == QLatin1String("t") && inInlineString) {
                inlineText += reader.readElementText();
            } else if (name == QLatin1String("mergeCell")) {
                mergedRanges.append(xmlAttribute(xml.attributes(), QStringLiteral("ref")));
            }
        } else if (xml.isEndElement()) {
            const QString name = xml.name().toString();
            if (name == QLatin1String("c") && inCell) {
                CellValue value;
                if (cellType == QLatin1String("s")) {
                    bool ok = false;
                    const int index = cellValue.toInt(&ok);
                    if (ok && index >= 0 && index < sharedStrings.size()) {
                        value.text = sharedStrings.at(index);
                    }
                } else if (cellType == QLatin1String("inlineStr")) {
                    value.text = inlineText;
                } else if (cellType == QLatin1String("b")) {
                    value.text = cellValue == QLatin1String("1") ? QStringLiteral("TRUE")
                                                                : QStringLiteral("FALSE");
                } else {
                    value.text = cellValue;
                }
                value.formula = cellFormula;
                if ((!value.text.isEmpty() || !value.formula.isEmpty()) && currentRow >= 0
                    && currentColumn >= 0) {
                    grid[currentRow][currentColumn] = value;
                }
                inCell = false;
            } else if (name == QLatin1String("is")) {
                inInlineString = false;
            }
        }
    }
    if (reader.hasError()) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("Could not read the worksheet"), reader.errorString());
    }

    TableData table;
    QHash<quint64, qsizetype> indices;
    for (auto row = grid.cbegin(); row != grid.cend(); ++row) {
        for (auto column = row.value().cbegin(); column != row.value().cend(); ++column) {
            TableCell cell;
            cell.row = row.key();
            cell.column = column.key();
            cell.text = composeCellText(column.value());
            indices.insert((static_cast<quint64>(cell.row) << 32) | static_cast<quint32>(cell.column),
                           table.cells.size());
            table.cells.append(cell);
        }
    }

    for (const QString &range : mergedRanges) {
        const QStringList corners = range.split(QLatin1Char(':'));
        CellPosition first;
        if (corners.isEmpty() || !parseCellReference(corners.first(), first)) {
            continue;
        }
        CellPosition last = first;
        if (corners.size() > 1) {
            parseCellReference(corners.at(1), last);
        }
        const quint64 key = (static_cast<quint64>(first.row) << 32) | static_cast<quint32>(first.column);
        TableCell *cell = nullptr;
        const auto index = indices.constFind(key);
        if (index != indices.constEnd()) {
            cell = &table.cells[*index];
        } else {
            TableCell created;
            created.row = first.row;
            created.column = first.column;
            indices.insert(key, table.cells.size());
            table.cells.append(created);
            cell = &table.cells.last();
        }
        cell->rowSpan = qMax(1, last.row - first.row + 1);
        cell->columnSpan = qMax(1, last.column - first.column + 1);
    }

    for (const TableCell &cell : table.cells) {
        table.rows = qMax(table.rows, cell.row + cell.rowSpan);
        table.columns = qMax(table.columns, cell.column + cell.columnSpan);
    }
    return table;
}

} // namespace

AdapterCapabilities XlsxAdapter::capabilities() const
{
    AdapterCapabilities capabilities;
    capabilities.canReadStructure = true;
    capabilities.canExtractText = true;
    capabilities.canExtractImages = false;
    capabilities.canInspectAccessibility = true;
    capabilities.notes << QStringLiteral("Cell formulas are kept as text next to the cached value.");
    capabilities.notes << QStringLiteral("Merged ranges become row and column spans.");
    capabilities.notes << QStringLiteral("Embedded drawings and images are not extracted yet.");
    return capabilities;
}

Result<Document> XlsxAdapter::load(const QString &path, const LoadOptions &options) const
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
    DocumentBuilder builder(path, QStringLiteral("xlsx"), id());
    builder.setMimeType(QStringLiteral("application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"));
    readCoreProperties(*package, builder.metadata());

    QString workbookPart = QStringLiteral("xl/workbook.xml");
    const Result<QHash<QString, Relationship>> rootRelationships = package->readRelationships(QString());
    if (!rootRelationships) {
        return std::unexpected(rootRelationships.error());
    }
    for (const Relationship &relationship : *rootRelationships) {
        if (!relationship.external && relationship.type.endsWith(QStringLiteral("/officeDocument"))) {
            workbookPart = relationship.target;
            break;
        }
    }
    if (!package->hasPart(workbookPart)) {
        return fail(ErrorCode::InvalidDocument,
                    QStringLiteral("The workbook package has no workbook part"), workbookPart);
    }
    const Result<QHash<QString, Relationship>> workbookRelationships =
        package->readRelationships(workbookPart);
    if (!workbookRelationships) {
        return std::unexpected(workbookRelationships.error());
    }
    const Result<QVector<SheetRef>> sheets = readSheets(*package, *workbookRelationships);
    if (!sheets) {
        return std::unexpected(sheets.error());
    }
    const QStringList sharedStrings = readSharedStrings(*package);

    for (const SheetRef &sheet : *sheets) {
        builder.startPage();
        QString title = sheet.name;
        if (sheet.hidden) {
            title += QStringLiteral(" (hidden)");
        }
        builder.addParagraph(title, BlockType::Heading, 1);
        if (sheet.part.isEmpty() || !package->hasPart(sheet.part)) {
            continue;
        }
        const Result<TableData> table = readSheetTable(*package, sheet.part, sharedStrings);
        if (!table) {
            return std::unexpected(table.error());
        }
        TableData data = *table;
        data.caption = sheet.name;
        builder.addTable(std::move(data));

        const Result<QHash<QString, Relationship>> sheetRelationships =
            package->readRelationships(sheet.part);
        if (sheetRelationships) {
            const Result<QByteArray> sheetData = package->readPart(sheet.part);
            if (sheetData) {
                SecureXmlReader reader(*sheetData);
                while (reader.readNext()) {
                    const QXmlStreamReader &xml = reader.stream();
                    if (!xml.isStartElement() || xml.name() != QLatin1String("hyperlink")) {
                        continue;
                    }
                    const QString reference = xmlAttribute(xml.attributes(), QStringLiteral("ref"));
                    const QString relationshipId =
                        xmlAttribute(xml.attributes(), QStringLiteral("id"), QStringLiteral("r"));
                    const auto relationship = sheetRelationships->constFind(relationshipId);
                    if (relationship != sheetRelationships->constEnd()) {
                        builder.addLink(relationship->target, reference);
                    }
                }
            }
        }
    }
    return builder.finish();
}

} // namespace averunie

