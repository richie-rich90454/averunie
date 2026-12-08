// GUI test for the Signatures panel: verify-button availability, the
// verification table and summary for a document with a synthetic signature
// dictionary, and accessible names of the path field and result table.

#include "GuiTestSupport.h"

#include <QApplication>
#include <QByteArray>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QVector>
#include <QtTest/QTest>

#include "pdf/security/SignatureVerifier.h"
#include "ui/components/SignaturesPanel.h"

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

/// A minimal PDF whose AcroForm holds one signature field. The /V dictionary
/// is the same shape the SignatureVerifier unit test parses; its /Contents is
/// not a CMS structure, so verification must honestly report failure.
QByteArray makeMinimalSignedPdf()
{
    QByteArray body = "%PDF-1.4\n";
    QVector<int> offsets;
    const auto addObject = [&](int number, const QByteArray &object) {
        offsets.append(body.size());
        body += QByteArray::number(number) + " 0 obj\n" + object + "\nendobj\n";
    };
    addObject(1, "<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [4 0 R] >> >>");
    addObject(2, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    addObject(3, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>");
    addObject(4,
              "<< /Type /Annot /Subtype /Widget /FT /Sig /T (approval) "
              "/Rect [0 0 100 50] /P 3 0 R /V << /Type /Sig "
              "/Filter /Adobe.PPKLite /SubFilter /adbe.pkcs7.detached "
              "/ByteRange [0 10 20 30] /Contents <00ff> "
              "/M (D:20240101000000Z) /Name (Ada Lovelace) "
              "/Reason (Integration) >> >>");

    const int xrefOffset = body.size();
    body += "xref\n0 5\n0000000000 65535 f \n";
    for (const int offset : offsets) {
        body += QByteArray::number(offset).rightJustified(10, '0') + " 00000 n \n";
    }
    body += "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n";
    body += QByteArray::number(xrefOffset) + "\n%%EOF\n";
    return body;
}

QString writePdf(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return {};
    }
    const QByteArray contents = makeMinimalSignedPdf();
    if (file.write(contents) != contents.size()) {
        return {};
    }
    file.close();
    return path;
}

} // namespace

class SignaturesPanelTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void verifyButtonAvailabilityMatchesVerifier();
    void verificationReportsWithoutClaimingTrust();
    void pathFieldAndVerificationTableHaveAccessibleNames();
};

void SignaturesPanelTest::verifyButtonAvailabilityMatchesVerifier()
{
    SignaturesPanel panel;
    QPushButton *verifyButton =
        byAccessibleName<QPushButton>(panel, QStringLiteral("Verify signatures cryptographically"));
    QVERIFY(verifyButton != nullptr);
    QCOMPARE(verifyButton->isEnabled(), SignatureVerifier::isAvailable());
}

void SignaturesPanelTest::verificationReportsWithoutClaimingTrust()
{
    if (!SignatureVerifier::isAvailable()) {
        QSKIP("qpdf and OpenSSL are not both part of this build.");
    }

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writePdf(directory.filePath(QStringLiteral("signed.pdf")));
    QVERIFY(!path.isEmpty());

    SignaturesPanel panel;
    panel.setDocumentPath(path);

    QLineEdit *pathEdit = byAccessibleName<QLineEdit>(panel, QStringLiteral("PDF file"));
    QPushButton *verifyButton =
        byAccessibleName<QPushButton>(panel, QStringLiteral("Verify signatures cryptographically"));
    QTableWidget *verificationTable =
        byAccessibleName<QTableWidget>(panel, QStringLiteral("Signature verification results"));
    QVERIFY(pathEdit != nullptr);
    QVERIFY(verifyButton != nullptr);
    QVERIFY(verificationTable != nullptr);
    QCOMPARE(pathEdit->text(), path);

    verifyButton->click();

    // Verification runs on a worker thread and returns through a queued call.
    QTRY_COMPARE_WITH_TIMEOUT(verificationTable->rowCount(), 1, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(verifyButton->isEnabled(), 15000);

    QCOMPARE(verificationTable->item(0, 0)->text(), QStringLiteral("approval"));
    const QString cryptographic = verificationTable->item(0, 1)->text();
    const QString trust = verificationTable->item(0, 2)->text();
    QVERIFY2(cryptographic.startsWith(QStringLiteral("Not verified")),
             qPrintable(cryptographic));
    QVERIFY2(!cryptographic.startsWith(QStringLiteral("Verified")),
             qPrintable(cryptographic));
    QCOMPARE(trust, QStringLiteral("Unknown"));

    // The summary label has no accessible name, so locate it by its content.
    QLabel *summary = nullptr;
    for (QLabel *label : panel.findChildren<QLabel *>()) {
        if (label->text().contains(QStringLiteral("Signature fields:"))) {
            summary = label;
            break;
        }
    }
    QVERIFY(summary != nullptr);
    QVERIFY2(summary->text().contains(QStringLiteral("Signature fields: 1.")),
             qPrintable(summary->text()));
    QVERIFY2(summary->text().contains(QStringLiteral("independent")),
             qPrintable(summary->text()));
    QVERIFY2(!summary->text().contains(QStringLiteral("Trusted")),
             qPrintable(summary->text()));
    QVERIFY2(!summary->text().contains(QStringLiteral("Verified")),
             qPrintable(summary->text()));
}

void SignaturesPanelTest::pathFieldAndVerificationTableHaveAccessibleNames()
{
    SignaturesPanel panel;
    QLineEdit *pathEdit = byAccessibleName<QLineEdit>(panel, QStringLiteral("PDF file"));
    QTableWidget *verificationTable =
        byAccessibleName<QTableWidget>(panel, QStringLiteral("Signature verification results"));
    QVERIFY(pathEdit != nullptr);
    QVERIFY(verificationTable != nullptr);
    QVERIFY(!pathEdit->accessibleName().trimmed().isEmpty());
    QVERIFY(!verificationTable->accessibleName().trimmed().isEmpty());
}

int main(int argc, char *argv[])
{
    prepareGuiTestEnvironment();
    QApplication application(argc, argv);
    configureGuiTestApplication();

    SignaturesPanelTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "SignaturesPanelTest.moc"
