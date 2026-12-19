#include "fdl/gui/dialogs/SettingsDialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include "fdl/gui/ui/FolderPicker.hpp"
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimeEdit>
#include <QToolButton>
#include <QVBoxLayout>

#include "fdl/gui/ui/DialogKit.hpp"

namespace fdl {

namespace {
QString joinExt(const std::vector<std::string>& v) {
    QStringList l;
    for (const auto& e : v) l << QString::fromStdString(e);
    return l.join(' ');
}

std::vector<std::string> splitExt(const QString& s) {
    std::vector<std::string> v;
    for (auto part : s.split(QRegularExpression(QStringLiteral("[\\s,;]+")), Qt::SkipEmptyParts)) {
        if (part.startsWith('.')) part.remove(0, 1);
        v.push_back(part.toLower().toStdString());
    }
    return v;
}
}  // namespace

SettingsDialog::SettingsDialog(const Settings& s, QWidget* parent) : QDialog(parent), base_(s) {
    setWindowTitle(tr("Options"));
    resize(600, 440);
    tabs_ = new QTabWidget;

    // General
    auto* gen = new QWidget;
    auto* gf = new QFormLayout(gen);
    dir_ = new QLineEdit(QString::fromStdString(s.downloadDir));
    auto* browse = new QToolButton;
    browse->setText(QStringLiteral("…"));
    connect(browse, &QToolButton::clicked, this, [this] {
        pickFolder(this, tr("Download folder"), dir_->text(), [this](const QString& d) { dir_->setText(d); });
    });
    auto* dirRow = new QHBoxLayout;
    dirRow->addWidget(dir_);
    dirRow->addWidget(browse);
    conns_ = new QSpinBox;
    conns_->setRange(1, 32);
    conns_->setValue(s.connections);
    concurrent_ = new QSpinBox;
    concurrent_->setRange(1, 64);
    concurrent_->setValue(s.maxConcurrent);
    idle_ = new QSpinBox;
    idle_->setRange(0, 1440);
    idle_->setSuffix(tr(" min"));
    idle_->setSpecialValueText(tr("Never"));
    idle_->setValue(s.idleQuitMinutes);
    idle_->setToolTip(tr("When nothing is downloading and no window is open, the engine exits after this long. "
                         "Paused downloads, their partial files and caches are kept; the browser extension starts it again."));
    limit_ = new QSpinBox;
    limit_->setRange(0, 10'000'000);
    limit_->setSuffix(tr(" KiB/s"));
    limit_->setSpecialValueText(tr("Unlimited"));
    limit_->setValue(int(s.speedLimit / 1024));
    useCats_ = new QCheckBox(tr("Save files into category folders"));
    useCats_->setChecked(s.useCategories);
    updates_ = new QCheckBox(tr("Check for new versions of fdl (once a day, from GitHub)"));
    updates_->setChecked(s.checkForUpdates);
    clipboard_ = new QCheckBox(tr("Watch the clipboard for download links"));
    clipboard_->setChecked(s.monitorClipboard);
    clipExt_ = new QLineEdit(joinExt(s.clipboardExtensions));
    gf->addRow(tr("Download folder:"), dirRow);
    adaptive_ = new QCheckBox(tr("Adaptive: start with 8 connections, add more while speed improves"));
    adaptive_->setChecked(s.adaptiveConnections);
    adaptive_->setToolTip(tr("Grows like TCP CUBIC and backs off when the server pushes back "
                             "(HTTP 429/503, refused connections) or extra connections stop helping."));
    extract_ = new QCheckBox(tr("Extract archives after download (.zip .7z .rar .tar.*)"));
    extract_->setChecked(s.autoExtract);
    deleteArchive_ = new QCheckBox(tr("Delete the archive after extracting"));
    deleteArchive_->setChecked(s.deleteArchiveAfterExtract);
    extractThreads_ = new QSpinBox;
    extractThreads_->setRange(0, 64);
    extractThreads_->setSpecialValueText(tr("All CPU cores"));
    extractThreads_->setValue(s.extractThreads);
    smart_ = new QCheckBox(tr("Smart downloads: a click in the browser starts the download at once"));
    smart_->setChecked(s.smartDownloads);
    smart_->setToolTip(tr("Downloads sent from the browser start without asking, with the folder and (for videos) the "
                          "quality, audio and subtitles you chose last time for that site - or the defaults. "
                          "Off: fdl shows a dialog first."));
    auto* forget = new QPushButton(tr("Forget what fdl has learned"));
    connect(forget, &QPushButton::clicked, this, [this, forget] {
        forgetHabits_ = true;
        forget->setText(tr("Will be forgotten when you press OK"));
        forget->setEnabled(false);
    });
    theme_ = new QComboBox;
    theme_->addItem(tr("Follow the system"), QStringLiteral("system"));
    theme_->addItem(tr("Light"), QStringLiteral("light"));
    theme_->addItem(tr("Dark"), QStringLiteral("dark"));
    theme_->setCurrentIndex(std::max(0, theme_->findData(QString::fromStdString(s.theme))));
    gf->addRow(tr("Appearance:"), theme_);
    accent_ = new QComboBox;
    for (const auto& [name, label] : {std::pair{"blue", tr("Blue")}, {"violet", tr("Violet")}, {"cyan", tr("Cyan")},
                                      {"emerald", tr("Emerald")}, {"amber", tr("Amber")}, {"rose", tr("Rose")},
                                      {"graphite", tr("Graphite")}})
        accent_->addItem(label, QString::fromLatin1(name));
    accent_->setCurrentIndex(std::max(0, accent_->findData(QString::fromStdString(s.accent))));
    gf->addRow(tr("Accent colour:"), accent_);
    gf->addRow(smart_);
    gf->addRow(forget);
    gf->addRow(tr("Max connections per download:"), conns_);
    gf->addRow(adaptive_);
    gf->addRow(tr("Simultaneous downloads:"), concurrent_);
    gf->addRow(tr("Stop the engine when idle:"), idle_);
    gf->addRow(tr("Speed limit:"), limit_);
    gf->addRow(useCats_);
    gf->addRow(clipboard_);
    gf->addRow(updates_);
    gf->addRow(tr("Clipboard extensions:"), clipExt_);
    gf->addRow(extract_);
    gf->addRow(deleteArchive_);
    gf->addRow(tr("Extraction threads (zip):"), extractThreads_);
    tabs_->addTab(gen, tr("General"));

    // Connection
    auto* con = new QWidget;
    auto* cf = new QFormLayout(con);
    proxy_ = new QLineEdit(QString::fromStdString(s.proxy));
    proxy_->setPlaceholderText(QStringLiteral("http://host:3128  ·  socks5h://host:1080"));
    ua_ = new QLineEdit(QString::fromStdString(s.userAgent));
    cf->addRow(tr("Proxy:"), proxy_);
    cf->addRow(tr("User agent:"), ua_);
    tabs_->addTab(con, tr("Connection"));

    // Scheduler
    auto* sch = new QWidget;
    auto* sf = new QFormLayout(sch);
    schedOn_ = new QCheckBox(tr("Only run queued downloads during this time window"));
    schedOn_->setChecked(s.schedule.enabled);
    start_ = new QTimeEdit(QTime(s.schedule.startMinute / 60, s.schedule.startMinute % 60));
    stop_ = new QTimeEdit(QTime(s.schedule.stopMinute / 60, s.schedule.stopMinute % 60));
    start_->setDisplayFormat(QStringLiteral("HH:mm"));
    stop_->setDisplayFormat(QStringLiteral("HH:mm"));
    sf->addRow(schedOn_);
    sf->addRow(tr("Start at:"), start_);
    sf->addRow(tr("Stop at:"), stop_);
    auto* note = new QLabel(tr("Downloads still running at the stop time go back to the queue."));
    note->setWordWrap(true);
    sf->addRow(note);
    tabs_->addTab(sch, tr("Scheduler"));

    // Categories
    auto* catPage = new QWidget;
    auto* cl = new QVBoxLayout(catPage);
    cats_ = new QTableWidget(0, 3);
    cats_->setHorizontalHeaderLabels({tr("Name"), tr("Extensions"), tr("Folder")});
    cats_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    cats_->verticalHeader()->hide();
    for (const auto& c : s.categories) {
        int r = cats_->rowCount();
        cats_->insertRow(r);
        cats_->setItem(r, 0, new QTableWidgetItem(QString::fromStdString(c.name)));
        cats_->setItem(r, 1, new QTableWidgetItem(joinExt(c.extensions)));
        cats_->setItem(r, 2, new QTableWidgetItem(QString::fromStdString(c.folder)));
    }
    auto* addCat = new QPushButton(tr("Add"));
    auto* delCat = new QPushButton(tr("Remove"));
    connect(addCat, &QPushButton::clicked, this, [this] {
        int r = cats_->rowCount();
        cats_->insertRow(r);
        cats_->editItem(cats_->item(r, 0));
    });
    connect(delCat, &QPushButton::clicked, this, [this] {
        if (cats_->currentRow() >= 0) cats_->removeRow(cats_->currentRow());
    });
    auto* catButtons = new QHBoxLayout;
    catButtons->addWidget(addCat);
    catButtons->addWidget(delCat);
    catButtons->addStretch();
    cl->addWidget(cats_);
    cl->addLayout(catButtons);
    tabs_->addTab(catPage, tr("Categories"));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    stylePrimary(buttons, buttons->button(QDialogButtonBox::Ok));
    auto* lay = dialogLayout(this);
    lay->addWidget(dialogHeader(Icon::Settings, tr("Options"), tr("Where files go, how fast, and how fdl behaves.")));
    lay->addWidget(tabs_, 1);
    lay->addWidget(buttons);
}

void SettingsDialog::showPage(Page p) { tabs_->setCurrentIndex(int(p)); }

Settings SettingsDialog::settings() const {
    Settings s = base_;
    s.downloadDir = dir_->text().trimmed().toStdString();
    s.connections = conns_->value();
    s.adaptiveConnections = adaptive_->isChecked();
    s.smartDownloads = smart_->isChecked();
    s.theme = theme_->currentData().toString().toStdString();
    s.accent = accent_->currentData().toString().toStdString();
    s.autoExtract = extract_->isChecked();
    s.deleteArchiveAfterExtract = deleteArchive_->isChecked();
    s.extractThreads = extractThreads_->value();
    s.maxConcurrent = concurrent_->value();
    s.idleQuitMinutes = idle_->value();
    s.speedLimit = std::int64_t(limit_->value()) * 1024;
    s.useCategories = useCats_->isChecked();
    s.monitorClipboard = clipboard_->isChecked();
    s.checkForUpdates = updates_->isChecked();
    s.clipboardExtensions = splitExt(clipExt_->text());
    s.proxy = proxy_->text().trimmed().toStdString();
    s.userAgent = ua_->text().trimmed().toStdString();
    s.schedule.enabled = schedOn_->isChecked();
    s.schedule.startMinute = start_->time().hour() * 60 + start_->time().minute();
    s.schedule.stopMinute = stop_->time().hour() * 60 + stop_->time().minute();
    s.categories.clear();
    auto text = [this](int r, int c) { auto* i = cats_->item(r, c); return i ? i->text().trimmed() : QString(); };
    for (int r = 0; r < cats_->rowCount(); ++r) {
        if (text(r, 0).isEmpty()) continue;
        s.categories.push_back({text(r, 0).toStdString(), splitExt(text(r, 1)), text(r, 2).toStdString()});
    }
    return s;
}

}  // namespace fdl
