#include "SettingsPage.h"

#include "core/services/SettingsBackup.h"
#include "core/services/SettingsService.h"
#include "pdf/compression/PdfCompressor.h"
#include "processing/ocr/LanguagePacks.h"
#include "processing/ocr/OcrEngine.h"
#include "storage/filesystem/AppPaths.h"
#include "ui/components/LanguagePackPanel.h"
#include "ui/shell/ShortcutCatalog.h"
#include "ui/theme/ThemeManager.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFont>
#include <QUrl>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

namespace averunie {
namespace {

QFormLayout *makeSection(QVBoxLayout *layout, const QString &title)
{
    auto *heading = new QLabel(title);
    heading->setObjectName(QStringLiteral("sectionTitle"));
    layout->addSpacing(10);
    layout->addWidget(heading);
    auto *form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(24);
    form->setVerticalSpacing(8);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->addLayout(form);
    return form;
}

QWidget *makePathRow(QWidget *parent, QLineEdit *&editor, const QString &placeholder)
{
    auto *row = new QWidget(parent);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    editor = new QLineEdit(row);
    editor->setPlaceholderText(placeholder);
    editor->setAccessibleName(placeholder);
    auto *browse = new QPushButton(QStringLiteral("Browse"), row);
    layout->addWidget(editor, 1);
    layout->addWidget(browse);
    QObject::connect(browse, &QPushButton::clicked, editor, [editor, parent]() {
        const QString path = QFileDialog::getOpenFileName(
            parent, QStringLiteral("Select executable"), QString(),
            QStringLiteral("Executables (*.exe);;All files (*)"));
        if (!path.isEmpty()) {
            editor->setText(path);
        }
    });
    return row;
}

} // namespace

SettingsPage::SettingsPage(SettingsService *settings, ThemeManager *themeManager, QWidget *parent)
    : QWidget(parent), m_settings(settings), m_themeManager(themeManager)
{
    buildUi();
    loadValues();
}

void SettingsPage::buildUi()
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *content = new QWidget(scroll);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(28, 24, 28, 24);
    layout->setSpacing(6);

    auto *title = new QLabel(QStringLiteral("Settings"), content);
    title->setObjectName(QStringLiteral("pageTitle"));
    layout->addWidget(title);
    auto *subtitle = new QLabel(QStringLiteral("Preferences apply immediately and are stored locally."), content);
    subtitle->setObjectName(QStringLiteral("subtle"));
    layout->addWidget(subtitle);

    QFormLayout *appearance = makeSection(layout, QStringLiteral("Appearance"));
    m_themeCombo = new QComboBox(content);
    m_themeCombo->addItem(QStringLiteral("Light"), QStringLiteral("light"));
    m_themeCombo->addItem(QStringLiteral("Dark"), QStringLiteral("dark"));
    m_themeCombo->addItem(QStringLiteral("High contrast"), QStringLiteral("contrast"));
    m_themeCombo->addItem(QStringLiteral("Follow system"), QStringLiteral("system"));
    appearance->addRow(QStringLiteral("Theme"), m_themeCombo);

    QFormLayout *reading = makeSection(layout, QStringLiteral("Reading"));
    m_readerFontCombo = new QComboBox(content);
    m_readerFontCombo->addItems({QStringLiteral("Noto Sans"), QStringLiteral("Noto Serif"),
                                 QStringLiteral("Georgia"), QStringLiteral("Segoe UI"),
                                 QStringLiteral("Atkinson Hyperlegible")});
    m_readerFontSize = new QSpinBox(content);
    m_readerFontSize->setRange(9, 36);
    m_readerFontSize->setSuffix(QStringLiteral(" pt"));
    m_readerThemeCombo = new QComboBox(content);
    m_readerThemeCombo->addItem(QStringLiteral("Light"), QStringLiteral("light"));
    m_readerThemeCombo->addItem(QStringLiteral("Dark"), QStringLiteral("dark"));
    m_readerThemeCombo->addItem(QStringLiteral("High contrast"), QStringLiteral("contrast"));
    m_readerThemeCombo->addItem(QStringLiteral("Muted gray"), QStringLiteral("muted"));
    reading->addRow(QStringLiteral("Reading font"), m_readerFontCombo);
    reading->addRow(QStringLiteral("Reading font size"), m_readerFontSize);
    reading->addRow(QStringLiteral("Reading theme"), m_readerThemeCombo);

    QFormLayout *ocr = makeSection(layout, QStringLiteral("Text recognition"));
    m_ocrLanguageCombo = new QComboBox(content);
    m_ocrLanguageCombo->setAccessibleName(QStringLiteral("OCR language"));
    m_ocrEngineCombo = new QComboBox(content);
    m_ocrEngineCombo->addItem(QStringLiteral("Automatic"), QStringLiteral("automatic"));
    m_ocrEngineCombo->addItem(QStringLiteral("Tesseract"), QStringLiteral("tesseract"));
    m_ocrEngineCombo->addItem(QStringLiteral("ONNX Runtime"), QStringLiteral("onnx"));
    m_ocrModeCombo = new QComboBox(content);
    m_ocrModeCombo->addItem(QStringLiteral("Fast"), QStringLiteral("fast"));
    m_ocrModeCombo->addItem(QStringLiteral("Balanced"), QStringLiteral("balanced"));
    m_ocrModeCombo->addItem(QStringLiteral("Accuracy-focused"), QStringLiteral("accuracy"));
    ocr->addRow(QStringLiteral("Language"), m_ocrLanguageCombo);
    ocr->addRow(QStringLiteral("Engine"), m_ocrEngineCombo);
    ocr->addRow(QStringLiteral("Mode"), m_ocrModeCombo);

    auto *languageGroup = new QGroupBox(QStringLiteral("Installed language data"), content);
    languageGroup->setAccessibleName(QStringLiteral("Installed language data"));
    auto *languageLayout = new QVBoxLayout(languageGroup);
    languageLayout->setContentsMargins(12, 16, 12, 12);
    m_languagePackPanel = new LanguagePackPanel(languageGroup);
    languageLayout->addWidget(m_languagePackPanel);
    layout->addWidget(languageGroup);

    QFormLayout *pdf = makeSection(layout, QStringLiteral("PDF processing"));
    m_compressionPresetCombo = new QComboBox(content);
    m_compressionPresetCombo->addItem(QStringLiteral("Lossless structural optimization"), QStringLiteral("lossless"));
    m_compressionPresetCombo->addItem(QStringLiteral("Balanced image optimization"), QStringLiteral("balanced"));
    m_compressionPresetCombo->addItem(QStringLiteral("Small file"), QStringLiteral("small"));
    m_compressionPresetCombo->addItem(QStringLiteral("Maximum (Ghostscript)"), QStringLiteral("maximum"));
    pdf->addRow(QStringLiteral("Default compression"), m_compressionPresetCombo);

    QFormLayout *batch = makeSection(layout, QStringLiteral("Batch processing"));
    m_batchConcurrency = new QSpinBox(content);
    m_batchConcurrency->setRange(1, 16);
    batch->addRow(QStringLiteral("Maximum concurrent jobs"), m_batchConcurrency);

    QFormLayout *performance = makeSection(layout, QStringLiteral("Performance"));
    m_cacheBudget = new QSpinBox(content);
    m_cacheBudget->setRange(32, 4096);
    m_cacheBudget->setSuffix(QStringLiteral(" MB"));
    performance->addRow(QStringLiteral("Page cache budget"), m_cacheBudget);

    auto *shortcutsGroup = new QGroupBox(QStringLiteral("Keyboard shortcuts"), content);
    shortcutsGroup->setAccessibleName(QStringLiteral("Keyboard shortcuts"));
    auto *shortcutsLayout = new QVBoxLayout(shortcutsGroup);
    shortcutsLayout->setContentsMargins(12, 16, 12, 12);
    shortcutsLayout->setSpacing(8);

    auto *shortcutsNote = new QLabel(
        QStringLiteral("Shortcuts follow the platform's standard keys where one exists, "
                       "for example Ctrl+S for Save on Windows."),
        shortcutsGroup);
    shortcutsNote->setObjectName(QStringLiteral("subtle"));
    shortcutsNote->setWordWrap(true);
    shortcutsLayout->addWidget(shortcutsNote);

    m_shortcutConflicts = new QLabel(shortcutsGroup);
    m_shortcutConflicts->setObjectName(QStringLiteral("subtle"));
    m_shortcutConflicts->setWordWrap(true);
    m_shortcutConflicts->setTextInteractionFlags(Qt::TextSelectableByMouse);
    shortcutsLayout->addWidget(m_shortcutConflicts);

    m_shortcutFilter = new QLineEdit(shortcutsGroup);
    m_shortcutFilter->setPlaceholderText(QStringLiteral("Filter shortcuts"));
    m_shortcutFilter->setAccessibleName(QStringLiteral("Filter shortcuts"));
    m_shortcutFilter->setClearButtonEnabled(true);
    shortcutsLayout->addWidget(m_shortcutFilter);

    m_shortcutTable = new QTableWidget(0, 3, shortcutsGroup);
    m_shortcutTable->setHorizontalHeaderLabels(
        {QStringLiteral("Action"), QStringLiteral("Shortcut"), QStringLiteral("Description")});
    m_shortcutTable->setAccessibleName(QStringLiteral("Keyboard shortcut reference"));
    m_shortcutTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_shortcutTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_shortcutTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_shortcutTable->setAlternatingRowColors(true);
    m_shortcutTable->setWordWrap(false);
    m_shortcutTable->verticalHeader()->setVisible(false);
    m_shortcutTable->horizontalHeader()->setStretchLastSection(true);
    m_shortcutTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_shortcutTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_shortcutTable->setMinimumHeight(260);
    shortcutsLayout->addWidget(m_shortcutTable);

    auto *shortcutsFooter = new QLabel(
        QStringLiteral("These are the built-in defaults. Changing individual shortcuts is "
                       "not available yet, so there are no custom values to reset."),
        shortcutsGroup);
    shortcutsFooter->setObjectName(QStringLiteral("subtle"));
    shortcutsFooter->setWordWrap(true);
    shortcutsLayout->addWidget(shortcutsFooter);
    layout->addWidget(shortcutsGroup);

    populateShortcuts();
    connect(m_shortcutFilter, &QLineEdit::textChanged, this, [this](const QString &text) {
        for (int row = 0; row < m_shortcutTable->rowCount(); ++row) {
            bool matches = text.isEmpty();
            for (int column = 0; column < m_shortcutTable->columnCount() && !matches; ++column) {
                const QTableWidgetItem *item = m_shortcutTable->item(row, column);
                matches = item != nullptr && item->text().contains(text, Qt::CaseInsensitive);
            }
            m_shortcutTable->setRowHidden(row, !matches);
        }
    });

    QFormLayout *integrations = makeSection(layout, QStringLiteral("External integrations"));
    QWidget *ghostscriptRow = makePathRow(
        content, m_ghostscriptPath, QStringLiteral("Path to the Ghostscript executable (optional)"));
    QWidget *libreOfficeRow = makePathRow(
        content, m_libreOfficePath, QStringLiteral("Path to the LibreOffice executable (optional)"));
    integrations->addRow(QStringLiteral("Ghostscript"), ghostscriptRow);
    integrations->addRow(QStringLiteral("LibreOffice"), libreOfficeRow);

    QFormLayout *diagnostics = makeSection(layout, QStringLiteral("Diagnostics"));
    auto *dataLocation = new QWidget(content);
    auto *dataLocationLayout = new QHBoxLayout(dataLocation);
    dataLocationLayout->setContentsMargins(0, 0, 0, 0);
    dataLocationLayout->setSpacing(6);
    auto *dataPathLabel = new QLabel(AppPaths::dataDirectory(), dataLocation);
    dataPathLabel->setObjectName(QStringLiteral("subtle"));
    dataPathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *openDataButton = new QPushButton(QStringLiteral("Open"), dataLocation);
    dataLocationLayout->addWidget(dataPathLabel, 1);
    dataLocationLayout->addWidget(openDataButton);
    connect(openDataButton, &QPushButton::clicked, this, []() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(AppPaths::dataDirectory()));
    });

    OcrEngine ocrEngine;
    const QString ocrStatus = ocrEngine.isAvailable()
        ? QStringLiteral("Available")
        : QStringLiteral("Unavailable: %1").arg(ocrEngine.unavailableReason());
    const QString qpdfStatus = PdfCompressor::isQpdfAvailable()
        ? QStringLiteral("Available")
        : QStringLiteral("Unavailable: qpdf is not present in this build");
    const QString ghostscript = PdfCompressor::findGhostscript();
    const QString ghostscriptStatus = ghostscript.isEmpty()
        ? QStringLiteral("Not found (optional)")
        : ghostscript;

    QString pdfStatus = QStringLiteral("Unavailable in this build");
#ifdef AVERUNIE_HAVE_QT_PDF
    pdfStatus = QStringLiteral("Available");
#endif

    diagnostics->addRow(QStringLiteral("Version"), new QLabel(QApplication::applicationVersion(), content));
    diagnostics->addRow(QStringLiteral("Data folder"), dataLocation);
    diagnostics->addRow(QStringLiteral("Portable mode"),
                        new QLabel(AppPaths::isPortable() ? QStringLiteral("Enabled") : QStringLiteral("Disabled"), content));
    diagnostics->addRow(QStringLiteral("PDF rendering"), new QLabel(pdfStatus, content));
    diagnostics->addRow(QStringLiteral("PDF structure engine"), new QLabel(qpdfStatus, content));
    diagnostics->addRow(QStringLiteral("Ghostscript"), new QLabel(ghostscriptStatus, content));
    diagnostics->addRow(QStringLiteral("Text recognition"), new QLabel(ocrStatus, content));

    const QString diagnosticsText = QStringList{
        QStringLiteral("Averunie %1").arg(QApplication::applicationVersion()),
        QStringLiteral("Data: %1").arg(AppPaths::dataDirectory()),
        QStringLiteral("Cache: %1").arg(AppPaths::cacheDirectory()),
        QStringLiteral("Logs: %1").arg(AppPaths::logDirectory()),
        QStringLiteral("Portable: %1").arg(AppPaths::isPortable() ? QStringLiteral("yes") : QStringLiteral("no")),
        QStringLiteral("PDF rendering: %1").arg(pdfStatus),
        QStringLiteral("PDF structure engine: %1").arg(qpdfStatus),
        QStringLiteral("Ghostscript: %1").arg(ghostscriptStatus),
        QStringLiteral("Text recognition: %1").arg(ocrStatus),
    }.join(QLatin1Char('\n'));
    auto *copyDiagnostics = new QPushButton(QStringLiteral("Copy diagnostics"), content);
    connect(copyDiagnostics, &QPushButton::clicked, this, [diagnosticsText]() {
        QApplication::clipboard()->setText(diagnosticsText);
    });
    diagnostics->addRow(QString(), copyDiagnostics);

    auto *backupRow = new QWidget(content);
    auto *backupLayout = new QHBoxLayout(backupRow);
    backupLayout->setContentsMargins(0, 0, 0, 0);
    backupLayout->setSpacing(6);
    auto *backupButton = new QPushButton(QStringLiteral("Backup"), backupRow);
    backupButton->setToolTip(QStringLiteral("Export the current preferences to a JSON file"));
    auto *restoreButton = new QPushButton(QStringLiteral("Restore"), backupRow);
    restoreButton->setToolTip(QStringLiteral("Import preferences from a JSON file"));
    auto *resetButton = new QPushButton(QStringLiteral("Reset"), backupRow);
    resetButton->setToolTip(QStringLiteral("Restore the built-in defaults"));
    backupLayout->addWidget(backupButton);
    backupLayout->addWidget(restoreButton);
    backupLayout->addWidget(resetButton);
    backupLayout->addStretch(1);
    diagnostics->addRow(QStringLiteral("Preferences"), backupRow);
    connect(backupButton, &QPushButton::clicked, this, &SettingsPage::backupSettings);
    connect(restoreButton, &QPushButton::clicked, this, &SettingsPage::restoreSettings);
    connect(resetButton, &QPushButton::clicked, this, &SettingsPage::resetSettings);

    layout->addStretch(1);
    scroll->setWidget(content);
    outer->addWidget(scroll);

    connect(m_themeCombo, &QComboBox::currentIndexChanged, this, [this]() {
        const Theme theme = ThemeManager::themeFromName(m_themeCombo->currentData().toString());
        m_themeManager->apply(theme);
        persistValues();
    });
    connect(m_readerFontCombo, &QComboBox::currentTextChanged, this, [this]() {
        persistValues();
        emit readerPreferencesChanged();
    });
    connect(m_readerFontSize, &QSpinBox::valueChanged, this, [this]() {
        persistValues();
        emit readerPreferencesChanged();
    });
    connect(m_readerThemeCombo, &QComboBox::currentIndexChanged, this, [this]() {
        persistValues();
        emit readerPreferencesChanged();
    });
    for (QComboBox *combo : {m_ocrLanguageCombo, m_ocrEngineCombo, m_ocrModeCombo,
                             m_compressionPresetCombo}) {
        connect(combo, &QComboBox::currentIndexChanged, this, [this]() { persistValues(); });
    }
    connect(m_batchConcurrency, &QSpinBox::valueChanged, this, [this]() { persistValues(); });
    connect(m_cacheBudget, &QSpinBox::valueChanged, this, [this]() { persistValues(); });
    connect(m_ghostscriptPath, &QLineEdit::editingFinished, this, [this]() { persistValues(); });
    connect(m_libreOfficePath, &QLineEdit::editingFinished, this, [this]() { persistValues(); });
    connect(m_languagePackPanel, &LanguagePackPanel::packsChanged,
            this, &SettingsPage::refreshOcrLanguages);
}

void SettingsPage::reload()
{
    loadValues();
}

void SettingsPage::loadValues()
{
    const QString theme = m_settings->stringValue(SettingsService::kTheme, QStringLiteral("light"));
    const int themeIndex = m_themeCombo->findData(theme);
    m_themeCombo->setCurrentIndex(themeIndex >= 0 ? themeIndex : 0);
    m_readerFontCombo->setCurrentText(
        m_settings->stringValue(SettingsService::kReaderFontFamily, QStringLiteral("Noto Sans")));
    m_readerFontSize->setValue(m_settings->intValue(SettingsService::kReaderFontSize, 12));
    const int readerThemeIndex = m_readerThemeCombo->findData(
        m_settings->stringValue(SettingsService::kReaderTheme, QStringLiteral("light")));
    m_readerThemeCombo->setCurrentIndex(readerThemeIndex >= 0 ? readerThemeIndex : 0);

    refreshOcrLanguages();
    const int engineIndex = m_ocrEngineCombo->findData(
        m_settings->stringValue(SettingsService::kOcrEngine, QStringLiteral("automatic")));
    m_ocrEngineCombo->setCurrentIndex(engineIndex >= 0 ? engineIndex : 0);
    const int modeIndex = m_ocrModeCombo->findData(
        m_settings->stringValue(SettingsService::kOcrMode, QStringLiteral("balanced")));
    m_ocrModeCombo->setCurrentIndex(modeIndex >= 0 ? modeIndex : 1);

    const int compressionIndex = m_compressionPresetCombo->findData(
        m_settings->stringValue(SettingsService::kCompressionPreset, QStringLiteral("lossless")));
    m_compressionPresetCombo->setCurrentIndex(compressionIndex >= 0 ? compressionIndex : 0);

    m_batchConcurrency->setValue(m_settings->intValue(SettingsService::kBatchConcurrency, 1));
    m_cacheBudget->setValue(m_settings->intValue(SettingsService::kCacheBudgetMb, 128));
    m_ghostscriptPath->setText(m_settings->stringValue(SettingsService::kGhostscriptPath));
    m_libreOfficePath->setText(m_settings->stringValue(SettingsService::kLibreOfficePath));
}

void SettingsPage::refreshOcrLanguages()
{
    QString configured =
        m_settings->stringValue(SettingsService::kOcrLanguage, QStringLiteral("eng"));
    if (configured.isEmpty()) {
        configured = QStringLiteral("eng");
    }

    const QSignalBlocker blocker(m_ocrLanguageCombo);
    m_ocrLanguageCombo->clear();
    for (const LanguagePack &pack : LanguagePacks::discoverInstalled()) {
        if (pack.present) {
            m_ocrLanguageCombo->addItem(pack.displayName, pack.code);
        }
    }
    if (m_ocrLanguageCombo->findData(configured) < 0) {
        m_ocrLanguageCombo->addItem(
            QStringLiteral("%1 (not installed)").arg(LanguagePacks::displayName(configured)),
            configured);
    }
    const int index = m_ocrLanguageCombo->findData(configured);
    m_ocrLanguageCombo->setCurrentIndex(index >= 0 ? index : 0);
}

void SettingsPage::populateShortcuts()
{
    const ShortcutCatalog catalog = ShortcutCatalog::defaultCatalog();
    m_shortcutTable->setRowCount(0);
    for (const ShortcutEntry &entry : catalog.entries()) {
        const int row = m_shortcutTable->rowCount();
        m_shortcutTable->insertRow(row);
        m_shortcutTable->setItem(row, 0, new QTableWidgetItem(entry.id));
        const QString sequence = entry.sequence.isEmpty()
            ? QStringLiteral("Unassigned")
            : entry.sequence.toString(QKeySequence::NativeText);
        m_shortcutTable->setItem(row, 1, new QTableWidgetItem(sequence));
        m_shortcutTable->setItem(row, 2, new QTableWidgetItem(entry.description));
    }

    const QStringList conflicts = catalog.conflicts();
    if (conflicts.isEmpty()) {
        m_shortcutConflicts->setText(QStringLiteral("No shortcut conflicts detected."));
        return;
    }

    m_shortcutConflicts->setText(
        QStringLiteral("Shortcut conflicts detected:\n%1").arg(conflicts.join(QLatin1Char('\n'))));
    QFont font = m_shortcutConflicts->font();
    font.setBold(true);
    m_shortcutConflicts->setFont(font);
}

void SettingsPage::persistValues()
{
    m_settings->setValue(SettingsService::kTheme, m_themeCombo->currentData());
    m_settings->setValue(SettingsService::kReaderFontFamily, m_readerFontCombo->currentText());
    m_settings->setValue(SettingsService::kReaderFontSize, m_readerFontSize->value());
    m_settings->setValue(SettingsService::kReaderTheme, m_readerThemeCombo->currentData());
    m_settings->setValue(SettingsService::kOcrLanguage, m_ocrLanguageCombo->currentData());
    m_settings->setValue(SettingsService::kOcrEngine, m_ocrEngineCombo->currentData());
    m_settings->setValue(SettingsService::kOcrMode, m_ocrModeCombo->currentData());
    m_settings->setValue(SettingsService::kCompressionPreset, m_compressionPresetCombo->currentData());
    m_settings->setValue(SettingsService::kBatchConcurrency, m_batchConcurrency->value());
    m_settings->setValue(SettingsService::kCacheBudgetMb, m_cacheBudget->value());
    m_settings->setValue(SettingsService::kGhostscriptPath, m_ghostscriptPath->text());
    m_settings->setValue(SettingsService::kLibreOfficePath, m_libreOfficePath->text());
}

void SettingsPage::applyLoadedState()
{
    loadValues();
    const Theme theme = ThemeManager::themeFromName(
        m_settings->stringValue(SettingsService::kTheme, QStringLiteral("light")));
    m_themeManager->apply(theme);
    emit readerPreferencesChanged();
}

void SettingsPage::backupSettings()
{
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Backup settings"),
        QStringLiteral("averunie-settings.json"), QStringLiteral("JSON files (*.json);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }

    SettingsBackup backup(m_settings);
    const Status status = backup.exportTo(path);
    if (!status) {
        QMessageBox::warning(this, QStringLiteral("Settings backup"), status.error().toString());
        return;
    }
    QMessageBox::information(this, QStringLiteral("Settings backup"),
                             QStringLiteral("Preferences were saved to\n%1").arg(path));
}

void SettingsPage::restoreSettings()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Restore settings"), QString(),
        QStringLiteral("JSON files (*.json);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }
    if (QMessageBox::question(
            this, QStringLiteral("Restore settings"),
            QStringLiteral("Replace the current preferences with the values from\n%1?").arg(path),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
        != QMessageBox::Yes) {
        return;
    }

    SettingsBackup backup(m_settings);
    const Result<SettingsBackup::ImportReport> result = backup.importFrom(path);
    if (!result) {
        QMessageBox::warning(this, QStringLiteral("Restore settings"), result.error().toString());
        return;
    }

    applyLoadedState();
    QString message = QStringLiteral("%1 preferences were restored.").arg(result->applied);
    if (!result->unknownKeys.isEmpty()) {
        message += QStringLiteral("\n\n%1 unrecognized keys were kept: %2")
                       .arg(result->unknownKeys.size())
                       .arg(result->unknownKeys.join(QStringLiteral(", ")));
    }
    QMessageBox::information(this, QStringLiteral("Restore settings"), message);
}

void SettingsPage::resetSettings()
{
    bool accepted = false;
    const QString token = QInputDialog::getText(
        this, QStringLiteral("Reset settings"),
        QStringLiteral("This restores every preference to its built-in default.\n"
                       "Type \"%1\" to continue.").arg(QLatin1String(SettingsBackup::kResetConfirmation)),
        QLineEdit::Normal, QString(), &accepted);
    if (!accepted) {
        return;
    }

    SettingsBackup backup(m_settings);
    const Status status = backup.resetToDefaults(token);
    if (!status) {
        QMessageBox::warning(this, QStringLiteral("Reset settings"), status.error().toString());
        return;
    }

    applyLoadedState();
    QMessageBox::information(this, QStringLiteral("Reset settings"),
                             QStringLiteral("Preferences were reset to their defaults."));
}

} // namespace averunie
