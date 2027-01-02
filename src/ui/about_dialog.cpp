// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/ui/about_dialog.hpp"

#include <QClipboard>
#include <QDialogButtonBox>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTextBrowser>
#include <QVBoxLayout>

#include "musacad/core/version.hpp"
#include "musacad/ui/translate.hpp"

namespace musacad::ui {

namespace {

QString resource(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

QString link(const QString& url, const QString& text) {
    return QStringLiteral("<a href=\"%1\">%2</a>").arg(url, text.toHtmlEscaped());
}

QTextBrowser* browser(QWidget* parent) {
    auto* b = new QTextBrowser(parent);
    b->setOpenExternalLinks(true);
    b->setFrameShape(QFrame::NoFrame);
    b->document()->setDocumentMargin(12);
    return b;
}

QString heading(const QString& text) {
    return QStringLiteral("<p style='font-size:13px; font-weight:600; margin-top:14px'>%1</p>").arg(text.toHtmlEscaped());
}

QString credits() {
    QString html = heading(Text::tr("Author and maintainer"));
    html += QStringLiteral("<p>%1</p>").arg(link(QStringLiteral("https://github.com/KiranPranay"), QStringLiteral("Pranay Kiran")));
    html += heading(Text::tr("Contributors"));
    html += QStringLiteral("<p>%1<br>%2</p>")
                .arg(Text::tr("Thank you to everyone who sends code, reports problems, writes documentation, "
                              "translates and supports Musa CAD.")
                         .toHtmlEscaped(),
                     link(QStringLiteral("https://github.com/MusaCAD/MusaCAD/graphs/contributors"),
                          Text::tr("Everyone who has contributed")));
    html += heading(Text::tr("Take part"));
    html += QStringLiteral("<p>%1<br>%2</p>")
                .arg(link(QStringLiteral("https://github.com/MusaCAD/MusaCAD/blob/main/CONTRIBUTING.md"),
                          Text::tr("Contribute code or a translation")),
                     link(QStringLiteral("https://musacad.org/donate/"), Text::tr("Support the project")));
    return html;
}

QString libraries() {
    const auto row = [](const QString& name, const QString& url, const QString& license, const QString& use) {
        return QStringLiteral("<tr><td style='padding:6px 16px 6px 0'>%1</td><td style='padding:6px 16px 6px 0'>%2</td>"
                              "<td style='padding:6px 0'>%3</td></tr>")
            .arg(link(url, name), license.toHtmlEscaped(), use.toHtmlEscaped());
    };
    QString html = QStringLiteral("<p>%1</p><table>")
                       .arg(Text::tr("Musa CAD uses these programs and libraries. Each has a license of its own.").toHtmlEscaped());
    html += row(QStringLiteral("Qt %1").arg(QLatin1String(qVersion())), QStringLiteral("https://www.qt.io/"),
                QStringLiteral("LGPL-3.0"), Text::tr("Windows, text, printing and networking"));
    html += row(QStringLiteral("Lua 5.4.9"), QStringLiteral("https://www.lua.org/"), QStringLiteral("MIT"),
                Text::tr("Runs the commands of modules"));
    html += row(QStringLiteral("Monocypher 4.0.3"), QStringLiteral("https://monocypher.org/"),
                QStringLiteral("BSD-2-Clause"), Text::tr("Checks the signed list of modules"));
    html += row(QStringLiteral("ODA File Converter"), QStringLiteral("https://www.opendesign.com/guestfiles/oda_file_converter"),
                Text::tr("Open Design Alliance terms"), Text::tr("Optional and separate: reads and writes DWG"));
    html += row(QStringLiteral("LibreDWG"), QStringLiteral("https://www.gnu.org/software/libredwg/"),
                QStringLiteral("GPL-3.0"), Text::tr("Optional and separate: reads and writes DWG"));
#if defined(Q_OS_WIN)
    html += row(QStringLiteral("Microsoft Visual C++ Runtime"), QStringLiteral("https://learn.microsoft.com/cpp/windows/"),
                Text::tr("Microsoft terms"), Text::tr("Runs the program"));
#endif
    html += QStringLiteral("</table><p>%1</p><p>%2</p>")
                .arg(Text::tr("Packages also hold the libraries that Qt itself needs.").toHtmlEscaped(),
                     link(QStringLiteral("https://github.com/MusaCAD/MusaCAD/blob/main/docs/THIRD_PARTY_LICENSES.md"),
                          Text::tr("The full list, with licenses")));
    return html;
}

QWidget* about_page(QWidget* parent) {
    const auto sv = [](std::string_view s) { return QString::fromUtf8(s.data(), static_cast<int>(s.size())); };
    auto* page = new QWidget(parent);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(24, 20, 24, 20);
    lay->setSpacing(8);
    lay->addStretch(1);
    auto* logo = new QLabel(page);
    logo->setPixmap(QIcon(QStringLiteral(":/branding/musacad_logo.svg")).pixmap(96, 96));
    logo->setAlignment(Qt::AlignCenter);
    lay->addWidget(logo);
    const auto line = [&](const QString& html) {
        auto* l = new QLabel(html, page);
        l->setTextFormat(Qt::RichText);
        l->setAlignment(Qt::AlignCenter);
        l->setWordWrap(true);
        l->setOpenExternalLinks(true);
        l->setTextInteractionFlags(Qt::TextBrowserInteraction);
        lay->addWidget(l);
    };
    line(QStringLiteral("<span style='font-size:20px; font-weight:600'>%1</span>").arg(sv(core::app_name())));
    line(Text::tr("Version %1").arg(sv(core::version_string())));
    line(Text::tr("Free and open source 2D CAD for technical, architectural and engineering drawings.").toHtmlEscaped());
    lay->addSpacing(8);
    const QString dot = QStringLiteral(" &nbsp;·&nbsp; ");
    line(QStringList{link(QStringLiteral("https://musacad.org/"), QStringLiteral("musacad.org")),
                     link(QStringLiteral("https://wiki.musacad.org/"), Text::tr("Documentation")),
                     link(QStringLiteral("https://github.com/MusaCAD/MusaCAD"), Text::tr("Source code")),
                     link(QStringLiteral("https://github.com/MusaCAD/MusaCAD/issues"), Text::tr("Report a problem"))}
             .join(dot));
    line(QStringList{link(QStringLiteral("https://musacad.org/privacy/"), Text::tr("Privacy policy")),
                     link(QStringLiteral("https://musacad.org/terms/"), Text::tr("Terms of use")),
                     link(QStringLiteral("https://github.com/MusaCAD/MusaCAD/security/advisories/new"),
                          Text::tr("Report a security problem"))}
             .join(dot));
    lay->addSpacing(8);
    line(Text::tr("© 2026 Pranay Kiran, %1<br>GNU LGPL-3.0-or-later").arg(Text::tr("Musa CAD contributors").toHtmlEscaped()));
    line(QStringLiteral("<span style='color:#9aa0a6'>%1</span>")
             .arg(Text::tr("AutoCAD is a registered trademark of Autodesk, Inc. Musa CAD is an independent project, "
                           "not affiliated with or endorsed by Autodesk.")
                      .toHtmlEscaped()));
    lay->addStretch(1);
    return page;
}

QWidget* build_page(const QString& build, QWidget* parent) {
    auto* page = new QWidget(parent);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(12, 12, 12, 12);
    auto* hint = new QLabel(Text::tr("Add these lines when you report a problem."), page);
    lay->addWidget(hint);
    auto* text = new QPlainTextEdit(build, page);
    text->setObjectName(QStringLiteral("AboutBuild"));
    text->setReadOnly(true);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    lay->addWidget(text, 1);
    auto* copy = new QPushButton(Text::tr("Copy"), page);
    lay->addWidget(copy, 0, Qt::AlignLeft);
    QObject::connect(copy, &QPushButton::clicked, page, [build, copy] {
        QGuiApplication::clipboard()->setText(build);
        copy->setText(Text::tr("Copied"));
    });
    return page;
}

QWidget* license_page(QWidget* parent) {
    auto* text = new QPlainTextEdit(parent);
    text->setReadOnly(true);
    text->setFrameShape(QFrame::NoFrame);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    // The LGPL adds its permissions to the GPL, so both belong to the license.
    text->setPlainText(Text::tr("Musa CAD is free software. You can use, share and change it under the GNU Lesser "
                                "General Public License, version 3 or any later version. What you draw with it is yours.") +
                       QStringLiteral("\n\n") +
                       Text::tr("It comes with no warranty. Check your work, especially dimensions and anything converted "
                                "from another format, before anyone builds from it, and keep backups.") +
                       QStringLiteral("\n\n\n") + resource(QStringLiteral(":/legal/lgpl.txt")) + QStringLiteral("\n\n\n") +
                       resource(QStringLiteral(":/legal/gpl.txt")) + QStringLiteral("\n\n\nLua\n\n") +
                       resource(QStringLiteral(":/legal/lua.txt")) + QStringLiteral("\n\n\nMonocypher\n\n") +
                       resource(QStringLiteral(":/legal/monocypher.txt")));
    return text;
}

} // namespace

AboutDialog::AboutDialog(const QString& build, QWidget* parent) : QDialog(parent) {
    setObjectName(QStringLiteral("AboutDialog"));
    setWindowTitle(Text::tr("About Musa CAD"));
    resize(640, 480);
    auto* lay = new QVBoxLayout(this);
    auto* tabs = new QTabWidget(this);
    tabs->setObjectName(QStringLiteral("AboutTabs"));
    tabs->addTab(about_page(tabs), Text::tr("About"));
    tabs->addTab(build_page(build, tabs), Text::tr("Build"));
    QTextBrowser* people = browser(tabs);
    people->setHtml(credits());
    tabs->addTab(people, Text::tr("Credits"));
    QTextBrowser* libs = browser(tabs);
    libs->setHtml(libraries());
    tabs->addTab(libs, Text::tr("Libraries"));
    tabs->addTab(license_page(tabs), Text::tr("License"));
    QTextBrowser* privacy = browser(tabs);
    // The code font of a rich text page has a size of its own, twice that of the text.
    privacy->setMarkdown(resource(QStringLiteral(":/legal/privacy.md")).remove(QLatin1Char('`')));
    tabs->addTab(privacy, Text::tr("Privacy"));
    lay->addWidget(tabs, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(buttons);
}

} // namespace musacad::ui
