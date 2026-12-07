#include "LanguagePackPanel.h"

#include "storage/filesystem/AppPaths.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QUrl>
#include <QVBoxLayout>

namespace averunie {
namespace {

QString formatSize(qint64 bytes)
{
    static const QStringList units = {
        QStringLiteral("B"), QStringLiteral("KB"), QStringLiteral("MB"), QStringLiteral("GB")};
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit < units.size() - 1) {
        value /= 1024.0;
        ++unit;
    }
    if (unit == 0) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    return QStringLiteral("%1 %2").arg(value, 0, 'f', 1).arg(units[unit]);
}

QString packSummary(const LanguagePack &pack, bool engineCompiledIn)
{
    QStringList parts;
    parts.append(QStringLiteral("%1 (%2)").arg(pack.displayName, pack.code));
    if (!pack.present) {
        parts.append(QStringLiteral("Not installed"));
        return parts.join(QStringLiteral("  \u00b7  "));
    }
    parts.append(QStringLiteral("Installed, %1").arg(formatSize(pack.fileSize)));
    parts.append(engineCompiledIn ? QStringLiteral("Engine ready")
                                  : QStringLiteral("Engine not available"));
    return parts.join(QStringLiteral("  \u00b7  "));
}

} // namespace

LanguagePackPanel::LanguagePackPanel(QWidget *parent) : QWidget(parent)
{
    buildUi();
    refresh();
}

void LanguagePackPanel::buildUi()
{
    setAccessibleName(QStringLiteral("Language data"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName(QStringLiteral("subtle"));
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setAccessibleName(QStringLiteral("Language data status"));
    layout->addWidget(m_statusLabel);

    m_list = new QListWidget(this);
    m_list->setAccessibleName(QStringLiteral("Installed language data"));
    m_list->setAccessibleDescription(QStringLiteral(
        "Every priority OCR language with its installation state, file size and whether "
        "this build of the OCR engine can use it."));
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setMinimumHeight(150);
    layout->addWidget(m_list, 1);

    m_directoryLabel = new QLabel(this);
    m_directoryLabel->setObjectName(QStringLiteral("subtle"));
    m_directoryLabel->setWordWrap(true);
    m_directoryLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_directoryLabel->setAccessibleName(QStringLiteral("Language data folder"));
    layout->addWidget(m_directoryLabel);

    auto *actions = new QWidget(this);
    auto *actionsLayout = new QHBoxLayout(actions);
    actionsLayout->setContentsMargins(0, 0, 0, 0);
    actionsLayout->setSpacing(6);

    m_importButton = new QPushButton(QStringLiteral("Import traineddata..."), actions);
    m_importButton->setAccessibleName(QStringLiteral("Import traineddata"));
    m_importButton->setToolTip(QStringLiteral("Copy a Tesseract language data file into the model folder"));

    m_showFolderButton = new QPushButton(QStringLiteral("Show folder"), actions);
    m_showFolderButton->setObjectName(QStringLiteral("quietButton"));
    m_showFolderButton->setAccessibleName(QStringLiteral("Show language data folder"));
    m_showFolderButton->setToolTip(QStringLiteral("Open the folder that holds the language data"));

    m_refreshButton = new QPushButton(QStringLiteral("Refresh"), actions);
    m_refreshButton->setObjectName(QStringLiteral("quietButton"));
    m_refreshButton->setAccessibleName(QStringLiteral("Refresh language data"));
    m_refreshButton->setToolTip(QStringLiteral("Scan the language data folders again"));

    actionsLayout->addWidget(m_importButton);
    actionsLayout->addWidget(m_showFolderButton);
    actionsLayout->addStretch(1);
    actionsLayout->addWidget(m_refreshButton);
    layout->addWidget(actions);

    QWidget::setTabOrder(m_list, m_importButton);
    QWidget::setTabOrder(m_importButton, m_showFolderButton);
    QWidget::setTabOrder(m_showFolderButton, m_refreshButton);

    connect(m_importButton, &QPushButton::clicked, this, &LanguagePackPanel::importPack);
    connect(m_showFolderButton, &QPushButton::clicked, this, &LanguagePackPanel::openModelFolder);
    connect(m_refreshButton, &QPushButton::clicked, this, &LanguagePackPanel::refresh);
}

void LanguagePackPanel::refresh()
{
    m_packs = LanguagePacks::discoverInstalled();
    const bool engineCompiledIn = LanguagePacks::tesseractCompiledIn();

    {
        const QSignalBlocker blocker(m_list);
        m_list->clear();
        for (const LanguagePack &pack : m_packs) {
            auto *item = new QListWidgetItem(packSummary(pack, engineCompiledIn), m_list);
            item->setData(Qt::UserRole, pack.code);
            item->setToolTip(pack.present ? pack.filePath : QStringLiteral("Not installed"));
        }
    }

    m_directoryLabel->setText(QStringLiteral("Language data folder: %1").arg(modelDirectory()));
    updateStatus();
    emit packsChanged();
}

void LanguagePackPanel::updateStatus()
{
    const QString reason = LanguagePacks::unavailableReason(m_packs);
    if (!reason.isEmpty()) {
        m_statusLabel->setText(reason);
        return;
    }
    const int usable = LanguagePacks::usableLanguages(m_packs).size();
    m_statusLabel->setText(
        usable == 1 ? QStringLiteral("1 language is ready for text recognition.")
                    : QStringLiteral("%1 languages are ready for text recognition.").arg(usable));
}

void LanguagePackPanel::importPack()
{
    const QString source = QFileDialog::getOpenFileName(
        this, QStringLiteral("Import language data"), QString(),
        QStringLiteral("Tesseract language data (*.traineddata);;All files (*)"));
    if (source.isEmpty()) {
        return;
    }

    const Result<QString> validation = LanguagePacks::validateFile(source);
    if (!validation) {
        QMessageBox::warning(this, QStringLiteral("Import language data"),
                             validation.error().toString());
        return;
    }
    const QString code = *validation;

    const QString targetDirectory = modelDirectory();
    const QString target = targetDirectory.isEmpty()
        ? QString()
        : QDir(targetDirectory).filePath(code + QStringLiteral(".traineddata"));
    bool overwrite = false;
    if (!target.isEmpty() && QFileInfo::exists(target)) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("Replace language data"),
            QStringLiteral("%1 (%2) is already installed.\n\nReplace the existing file?")
                .arg(LanguagePacks::displayName(code), code),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            return;
        }
        overwrite = true;
    }

    const Result<QString> imported = LanguagePacks::importFile(source, overwrite);
    if (!imported) {
        QMessageBox::warning(this, QStringLiteral("Import language data"),
                             imported.error().toString());
        return;
    }

    refresh();
}

void LanguagePackPanel::openModelFolder()
{
    const QString directory = modelDirectory();
    if (directory.isEmpty() || !QDir().mkpath(directory)) {
        QMessageBox::warning(
            this, QStringLiteral("Language data folder"),
            QStringLiteral("The language data folder could not be created:\n%1").arg(directory));
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(directory));
}

QString LanguagePackPanel::modelDirectory()
{
    const QString modelDirectory = AppPaths::modelDirectory();
    if (modelDirectory.isEmpty()) {
        return {};
    }
    return QDir(modelDirectory).filePath(QStringLiteral("tesseract"));
}

} // namespace averunie
