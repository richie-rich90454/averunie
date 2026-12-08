// GUI test for the Security tab of PdfToolsPage: control discovery, password
// masking, an encrypt/decrypt round trip, the redaction confirmation gate and
// the permission checkbox mapping.

#include "GuiTestSupport.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPointF>
#include <QPushButton>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QTest>

#include <array>

#include "pdf/redaction/PdfRedactor.h"
#include "pdf/security/PdfEncryption.h"
#include "ui/pdf/PdfToolsPage.h"

using namespace averunie;
using namespace averunie::test::gui;

namespace {

template <typename T>
T *byAccessibleName(QWidget &root, const QString &name)
{
    for (T *widget : root.findChildren<T *>()) {
        if (widget->accessibleName() == name) {
            return widget;
        }
    }
    return nullptr;
}

struct SecurityControls
{
    QTabWidget *tabs = nullptr;
    QLineEdit *encryptInput = nullptr;
    QLineEdit *encryptOutput = nullptr;
    QLineEdit *userPassword = nullptr;
    QLineEdit *ownerPassword = nullptr;
    QLineEdit *decryptPassword = nullptr;
    QLineEdit *redactInput = nullptr;
    QLineEdit *redactOutput = nullptr;
    QPushButton *encryptButton = nullptr;
    QPushButton *decryptButton = nullptr;
    QPushButton *redactButton = nullptr;
    QPushButton *addRegionButton = nullptr;
    QLabel *encryptReport = nullptr;
    QLabel *redactReport = nullptr;
    QLabel *availability = nullptr;
    std::array<QCheckBox *, 6> permissions{};
    std::array<QDoubleSpinBox *, 4> regionSpins{};
};

SecurityControls findSecurityControls(PdfToolsPage &page)
{
    SecurityControls controls;
    controls.tabs = page.findChild<QTabWidget *>();
    if (controls.tabs != nullptr) {
        for (int index = 0; index < controls.tabs->count(); ++index) {
            if (controls.tabs->tabText(index) == QStringLiteral("Security")) {
                controls.tabs->setCurrentIndex(index);
            }
        }
    }

    controls.encryptInput =
        byAccessibleName<QLineEdit>(page, QStringLiteral("Input PDF for encryption"));
    controls.encryptOutput =
        byAccessibleName<QLineEdit>(page, QStringLiteral("Encrypted output PDF"));
    controls.userPassword = byAccessibleName<QLineEdit>(page, QStringLiteral("User password"));
    controls.ownerPassword = byAccessibleName<QLineEdit>(page, QStringLiteral("Owner password"));
    controls.decryptPassword =
        byAccessibleName<QLineEdit>(page, QStringLiteral("Password for the protected PDF"));
    controls.redactInput =
        byAccessibleName<QLineEdit>(page, QStringLiteral("Input PDF for redaction"));
    controls.redactOutput =
        byAccessibleName<QLineEdit>(page, QStringLiteral("Redacted output PDF"));

    controls.encryptButton = byAccessibleName<QPushButton>(page, QStringLiteral("Encrypt the PDF"));
    controls.decryptButton = byAccessibleName<QPushButton>(page, QStringLiteral("Decrypt the PDF"));
    controls.redactButton = byAccessibleName<QPushButton>(page, QStringLiteral("Redact the PDF"));
    controls.addRegionButton =
        byAccessibleName<QPushButton>(page, QStringLiteral("Add redaction region"));

    controls.encryptReport = byAccessibleName<QLabel>(page, QStringLiteral("Encryption result"));
    controls.redactReport = byAccessibleName<QLabel>(page, QStringLiteral("Redaction result"));
    controls.availability =
        byAccessibleName<QLabel>(page, QStringLiteral("Security tools availability"));

    const std::array<QString, 6> permissionNames{
        QStringLiteral("Print"),
        QStringLiteral("High-quality print"),
        QStringLiteral("Modify content"),
        QStringLiteral("Extract text and images"),
        QStringLiteral("Annotate and fill forms"),
        QStringLiteral("Assemble pages")};
    for (std::size_t index = 0; index < permissionNames.size(); ++index) {
        controls.permissions[index] =
            byAccessibleName<QCheckBox>(page, permissionNames[index]);
    }

    const std::array<QString, 4> rectNames{
        QStringLiteral("Redaction region x"), QStringLiteral("Redaction region y"),
        QStringLiteral("Redaction region width"), QStringLiteral("Redaction region height")};
    for (std::size_t index = 0; index < rectNames.size(); ++index) {
        controls.regionSpins[index] =
            byAccessibleName<QDoubleSpinBox>(page, rectNames[index]);
    }
    return controls;
}

/// Registers one system font when the platform has none, so the generated PDF
/// really contains the drawn text.
void ensureFontDatabase()
{
    if (!QFontDatabase::families().isEmpty()) {
        return;
    }
    for (const QString &path : {QStringLiteral("C:/Windows/Fonts/arial.ttf"),
                                QStringLiteral("C:/Windows/Fonts/segoeui.ttf"),
                                QStringLiteral("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf")}) {
        if (QFileInfo::exists(path) && QFontDatabase::addApplicationFont(path) >= 0) {
            break;
        }
    }
    if (!QFontDatabase::families().isEmpty()) {
        QApplication::setFont(QFont(QFontDatabase::families().constFirst()));
    }
}

bool writeTestPdf(const QString &path)
{
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(72);
    writer.setPageMargins(QMarginsF(0, 0, 0, 0));
    writer.setTitle(QStringLiteral("Averunie security tools test"));

    QPainter painter(&writer);
    if (!painter.isActive()) {
        return false;
    }
    ensureFontDatabase();
    QFont font = QApplication::font();
    font.setPointSize(20);
    painter.setFont(font);
    painter.drawText(QPointF(72, 100), QStringLiteral("SECRET-SENTINEL-TOKEN"));
    painter.drawText(QPointF(72, 300), QStringLiteral("PUBLIC-SURVIVOR-TEXT"));
    painter.end();
    return QFileInfo::exists(path) && QFileInfo(path).size() > 0;
}

QByteArray fileHash(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
}

bool runEncryptionThroughUi(SecurityControls &controls, const QString &input,
                            const QString &output, const QString &user,
                            const QString &owner)
{
    controls.encryptInput->setText(input);
    controls.encryptOutput->setText(output);
    controls.userPassword->setText(user);
    controls.ownerPassword->setText(owner);
    controls.encryptReport->clear();
    controls.encryptButton->click();
    return QTest::qWaitFor(
        [&controls] {
            const QString text = controls.encryptReport->text();
            return !text.isEmpty() && text != QStringLiteral("Encrypting...");
        },
        30000);
}

void addRedactionRegion(SecurityControls &controls, double x, double y, double width,
                        double height)
{
    controls.regionSpins[0]->setValue(x);
    controls.regionSpins[1]->setValue(y);
    controls.regionSpins[2]->setValue(width);
    controls.regionSpins[3]->setValue(height);
    controls.addRegionButton->click();
}

/// Clicks a button of the next modal message box, from inside its event loop.
void scheduleMessageBoxClick(const QString &buttonText, bool &sawDialog)
{
    QTimer::singleShot(0, [buttonText, &sawDialog] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (box == nullptr) {
            return;
        }
        sawDialog = true;
        for (QAbstractButton *button : box->buttons()) {
            if (button->text() == buttonText) {
                button->click();
                return;
            }
        }
    });
}

} // namespace

class SecurityToolsTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void securityTabControlsAreDiscoverable();
    void encryptionControlsFollowQpdfAvailability();
    void encryptAndDecryptRoundTrip();
    void redactionRequiresConfirmation();
    void permissionCheckboxesMapToRequest();

private:
    QTemporaryDir m_directory;
    QString m_input;
};

void SecurityToolsTest::initTestCase()
{
    QVERIFY(m_directory.isValid());
    m_input = m_directory.filePath(QStringLiteral("input.pdf"));
    QVERIFY(writeTestPdf(m_input));
}

void SecurityToolsTest::securityTabControlsAreDiscoverable()
{
    PdfToolsPage page;
    const SecurityControls controls = findSecurityControls(page);
    QVERIFY(controls.tabs != nullptr);
    QVERIFY(controls.encryptInput != nullptr);
    QVERIFY(controls.encryptOutput != nullptr);
    QVERIFY(controls.userPassword != nullptr);
    QVERIFY(controls.ownerPassword != nullptr);
    QVERIFY(controls.decryptPassword != nullptr);
    QVERIFY(controls.redactInput != nullptr);
    QVERIFY(controls.redactOutput != nullptr);
    QVERIFY(controls.encryptButton != nullptr);
    QVERIFY(controls.decryptButton != nullptr);
    QVERIFY(controls.redactButton != nullptr);
    QVERIFY(controls.addRegionButton != nullptr);
    QVERIFY(controls.encryptReport != nullptr);
    QVERIFY(controls.redactReport != nullptr);
    QVERIFY(controls.availability != nullptr);
    for (QCheckBox *check : controls.permissions) {
        QVERIFY(check != nullptr);
    }
    for (QDoubleSpinBox *spin : controls.regionSpins) {
        QVERIFY(spin != nullptr);
    }
}

void SecurityToolsTest::encryptionControlsFollowQpdfAvailability()
{
    PdfToolsPage page;
    SecurityControls controls = findSecurityControls(page);

    // Passwords are always masked, whether or not qpdf is present.
    QCOMPARE(controls.userPassword->echoMode(), QLineEdit::Password);
    QCOMPARE(controls.ownerPassword->echoMode(), QLineEdit::Password);
    QCOMPARE(controls.decryptPassword->echoMode(), QLineEdit::Password);

    if (PdfEncryption::isAvailable()) {
        QVERIFY(controls.encryptButton->isEnabled());
        QVERIFY(controls.decryptButton->isEnabled());
        for (QCheckBox *check : controls.permissions) {
            QVERIFY(check->isEnabled());
        }
    } else {
        QVERIFY(!controls.encryptButton->isEnabled());
        QVERIFY(!controls.decryptButton->isEnabled());
        for (QCheckBox *check : controls.permissions) {
            QVERIFY(!check->isEnabled());
        }
    }

    // High-quality print is only meaningful while printing is allowed.
    controls.permissions[0]->setChecked(false);
    QVERIFY(!controls.permissions[1]->isEnabled());
    controls.permissions[0]->setChecked(true);
}

void SecurityToolsTest::encryptAndDecryptRoundTrip()
{
    if (!PdfEncryption::isAvailable()) {
        QSKIP("qpdf is not available in this build, so PDF encryption cannot be exercised.");
    }

    PdfToolsPage page;
    SecurityControls controls = findSecurityControls(page);
    const QString userPassword = QStringLiteral("user-secret");
    const QString ownerPassword = QStringLiteral("owner-secret");
    const QString encrypted = m_directory.filePath(QStringLiteral("encrypted.pdf"));

    QVERIFY(controls.encryptButton->isEnabled());
    QVERIFY(runEncryptionThroughUi(controls, m_input, encrypted, userPassword, ownerPassword));
    QVERIFY2(QFileInfo::exists(encrypted), qPrintable(controls.encryptReport->text()));
    QVERIFY(controls.encryptReport->text().contains(QStringLiteral("Encryption: AES-256")));

    // A wrong password must not open the output, so it really requires one.
    PdfDecryptRequest wrong;
    wrong.inputPath = encrypted;
    wrong.outputPath = m_directory.filePath(QStringLiteral("wrong-password.pdf"));
    wrong.password = QStringLiteral("not-the-password");
    const auto wrongResult = PdfEncryption::decrypt(wrong);
    QVERIFY(!wrongResult);
    QCOMPARE(wrongResult.error().code, ErrorCode::PasswordRequired);
    QVERIFY(!QFileInfo::exists(wrong.outputPath));

    PdfDecryptRequest correct;
    correct.inputPath = encrypted;
    correct.outputPath = m_directory.filePath(QStringLiteral("decrypted.pdf"));
    correct.password = userPassword;
    const auto correctResult = PdfEncryption::decrypt(correct);
    if (!correctResult.has_value()) {
        QFAIL(qPrintable(correctResult.error().toString()));
    }
    QVERIFY(QFileInfo::exists(correct.outputPath));
}

void SecurityToolsTest::redactionRequiresConfirmation()
{
    if (!PdfRedactor::isAvailable()) {
        QSKIP("qpdf is not available in this build, so PDF redaction cannot be exercised.");
    }

    PdfToolsPage page;
    SecurityControls controls = findSecurityControls(page);
    const QByteArray originalHash = fileHash(m_input);
    QVERIFY(!originalHash.isEmpty());

    const QString rejectedOutput = m_directory.filePath(QStringLiteral("rejected-redaction.pdf"));
    controls.redactInput->setText(m_input);
    controls.redactOutput->setText(rejectedOutput);
    addRedactionRegion(controls, 0.08, 0.08, 0.60, 0.08);
    QVERIFY(controls.redactButton->isEnabled());

    // Rejecting the confirmation must do nothing at all.
    bool sawDialog = false;
    scheduleMessageBoxClick(QStringLiteral("Cancel"), sawDialog);
    controls.redactButton->click();
    QVERIFY(sawDialog);
    QVERIFY(!QFileInfo::exists(rejectedOutput));
    QCOMPARE(fileHash(m_input), originalHash);

    // Accepting it writes the output and leaves the input untouched.
    const QString acceptedOutput = m_directory.filePath(QStringLiteral("accepted-redaction.pdf"));
    controls.redactOutput->setText(acceptedOutput);
    sawDialog = false;
    scheduleMessageBoxClick(QStringLiteral("Redact"), sawDialog);
    controls.redactButton->click();
    QVERIFY(sawDialog);
    QVERIFY(QTest::qWaitFor(
        [&controls] {
            const QString text = controls.redactReport->text();
            return !text.isEmpty() && text != QStringLiteral("Redacting...");
        },
        60000));
    QVERIFY2(QFileInfo::exists(acceptedOutput), qPrintable(controls.redactReport->text()));
    QCOMPARE(fileHash(m_input), originalHash);
}

void SecurityToolsTest::permissionCheckboxesMapToRequest()
{
    if (!PdfEncryption::isAvailable()) {
        QSKIP("qpdf is not available in this build, so PDF permissions cannot be exercised.");
    }

    PdfToolsPage page;
    SecurityControls controls = findSecurityControls(page);
    controls.permissions[0]->setChecked(true);  // Print
    controls.permissions[1]->setChecked(false); // High-quality print
    controls.permissions[2]->setChecked(false); // Modify content
    controls.permissions[3]->setChecked(true);  // Extract text and images
    controls.permissions[4]->setChecked(false); // Annotate and fill forms
    controls.permissions[5]->setChecked(false); // Assemble pages

    const QString output = m_directory.filePath(QStringLiteral("permissions.pdf"));
    QVERIFY(runEncryptionThroughUi(controls, m_input, output, QStringLiteral("user-secret"),
                                   QStringLiteral("owner-secret")));

    // The report reads the effective permissions back from the written file.
    const QString expected = QStringLiteral(
        "Permissions: print yes, high-quality print no, modify no, extract yes, "
        "annotate no, assemble no");
    QVERIFY2(controls.encryptReport->text().contains(expected),
             qPrintable(controls.encryptReport->text()));
}

int main(int argc, char *argv[])
{
    prepareGuiTestEnvironment();
    QApplication application(argc, argv);
    configureGuiTestApplication();

    SecurityToolsTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "SecurityToolsTest.moc"
