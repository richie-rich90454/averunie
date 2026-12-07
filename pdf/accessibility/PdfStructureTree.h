#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include "core/errors/Result.h"

namespace averunie {

/// Coarse classification of a PDF structure type (/S).
///
/// The PDF role map is open-ended, so anything Averunie does not recognize
/// stays Other or Unknown instead of being guessed.
enum class StructureRole
{
    Unknown,
    Document,
    Part,
    Section,
    Article,
    Heading,
    Paragraph,
    List,
    ListItem,
    ListLabel,
    ListBody,
    Table,
    TableRow,
    TableHeader,
    TableData,
    Figure,
    Formula,
    Link,
    Form,
    Caption,
    Note,
    Quote,
    Span,
    Ruby,
    Math,
    Artifact,
    Other
};

/// Classify a structure type name such as "H2", "P" or "Figure". A leading
/// slash is optional, matching how the name is stored in the PDF.
[[nodiscard]] StructureRole classifyStructureRole(const QString &role);
[[nodiscard]] QString structureRoleName(StructureRole role);

/// The outline level of a heading role: H1..H6 map to 1..6. Every other role,
/// including a bare H, maps to 0 because its level is not stated.
[[nodiscard]] int structureHeadingLevel(const QString &role);

/// One raw node read from the structure tree object graph, before the bounded
/// builder walks it. All indices refer to the node vector.
struct StructureNode
{
    QString role;
    QString altText;
    QString language;
    QString tooltip;
    int pageIndex = -1;
    QVector<int> mcids;
    QVector<int> kids;
    /// False when a reference could not be resolved to a real object.
    bool resolved = true;
};

struct StructureLimits
{
    int maxDepth = 64;
    int maxElements = 20000;
};

/// One element of the bounded structure tree.
struct StructureElement
{
    int index = -1;
    QString role;
    StructureRole roleKind = StructureRole::Unknown;
    int headingLevel = 0;
    QString altText;
    QString language;
    QString tooltip;
    int pageIndex = -1;
    QVector<int> mcids;
    int parent = -1;
    QVector<int> children;
    /// True when a child reference was cyclic, duplicated or out of bounds.
    bool malformed = false;
};

/// One AcroForm field and its /TU tooltip.
struct StructureFormField
{
    QString name;
    QString tooltip;
    int pageIndex = -1;
};

/// A tagged-PDF structure tree, flattened in document order.
struct PdfStructureTree
{
    bool tagged = false;
    bool marked = false;
    bool hasMarkInfo = false;
    QString documentTitle;
    QString documentLanguage;
    QString structTreeRootLanguage;
    QVector<StructureElement> elements;
    QVector<int> roots;
    QVector<StructureFormField> formFields;
    int maxDepth = 0;
    /// Branches dropped because of the depth, size or duplicate-reference guard.
    int truncatedBranches = 0;
    bool cycleDetected = false;
    QStringList notes;

    [[nodiscard]] bool isEmpty() const { return elements.isEmpty(); }
    [[nodiscard]] int elementCount() const { return static_cast<int>(elements.size()); }
};

/// Build a bounded tree from raw nodes.
///
/// A node that is already on the current path is a cycle: it is dropped and
/// the parent is marked malformed. A node reached twice by different paths is
/// a duplicate reference and is dropped the same way. Depth and element count
/// are capped by `limits`.
[[nodiscard]] PdfStructureTree buildStructureTree(const QVector<StructureNode> &nodes,
                                                  const QVector<int> &roots,
                                                  StructureLimits limits = {});

struct PdfStructureRequest
{
    QString path;
    /// Password for an encrypted document. It is never logged or stored.
    QString password;

    [[nodiscard]] Status validate() const;
};

/// Reads the tagged-PDF structure tree through qpdf.
///
/// Without qpdf the read fails with ExternalToolUnavailable. The reader is
/// bounded: cyclic references, excessive nesting and oversized trees are cut
/// off and recorded in the returned notes.
class PdfStructureReader
{
public:
    PdfStructureReader() = default;

    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] static QString unavailableReason();

    [[nodiscard]] static Result<PdfStructureTree> read(const PdfStructureRequest &request);
};

} // namespace averunie
