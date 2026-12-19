#include "fdl/gui/dialogs/AddDownloadDialog.hpp"

#include <QApplication>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <thread>

#include "fdl/gui/app/Format.hpp"
#include "fdl/gui/ui/ElidedLabel.hpp"
#include "fdl/gui/ui/FileBadge.hpp"
#include "fdl/gui/ui/FolderPicker.hpp"
#include "fdl/gui/ui/Icons.hpp"
#include "fdl/net/Url.hpp"
#include "fdl/util/Checksum.hpp"

namespace fdl {

namespace {
QLabel* caption(const QString& text) {
    auto* l = new QLabel(text);
    l->setProperty("section", true);
    l->setContentsMargins(0, 0, 0, 0);
    return l;
}
QLabel* pill() {
    auto* l = new QLabel;
    l->setProperty("pill", true);
    return l;
}
}  // namespace

AddDownloadDialog::AddDownloadDialog(const Settings& settings, const DownloadRequest& prefill, QWidget* parent)
    : QDialog(parent), settings_(settings), base_(prefill) {
    setWindowTitle(tr("Download file"));
    setMinimumWidth(560);
    setSizeGripEnabled(false);

    // ---- the address ----
    url_ = new QLineEdit(QString::fromStdString(prefill.url));
    url_->setPlaceholderText(tr("Paste a link"));
    url_->addAction(icon(Icon::Link), QLineEdit::LeadingPosition);
    url_->setClearButtonEnabled(true);

    // ---- what the server says: always the same card, only its text changes ----
    auto* card = new QWidget;
    card->setProperty("card", true);
    card->setFixedHeight(92);
    badge_ = new FileBadge(52);
    name_ = new QLineEdit(QString::fromStdString(prefill.fileName));
    name_->setPlaceholderText(tr("File name (automatic)"));
    name_->setFrame(false);
    name_->setStyleSheet(QStringLiteral("QLineEdit { background: transparent; border: 0; padding: 2px 0; font-size: 15px; font-weight: 600; }"));
    connect(name_, &QLineEdit::textEdited, this, [this] {
        renamed_ = !name_->text().trimmed().isEmpty();
        badge_->setFileName(name_->text());
    });
    size_ = new QLabel(tr("Checking…"));
    size_->setStyleSheet(QStringLiteral("font-size: 15px; font-weight: 700;"));
    size_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    size_->setMinimumWidth(96);
    resume_ = pill();
    host_ = pill();
    auto* chips = new QHBoxLayout;
    chips->setSpacing(6);
    chips->addWidget(resume_);
    chips->addWidget(host_);
    chips->addStretch(1);
    auto* mid = new QVBoxLayout;
    mid->setSpacing(6);
    mid->addWidget(name_);
    mid->addLayout(chips);
    auto* cl = new QHBoxLayout(card);
    cl->setContentsMargins(16, 12, 16, 12);
    cl->setSpacing(14);
    cl->addWidget(badge_);
    cl->addLayout(mid, 1);
    cl->addWidget(size_);
    badge_->setFileName(name_->text());

    // ---- where it goes ----
    category_ = new QComboBox;
    category_->addItem(tr("General"));
    for (const auto& c : settings.categories) category_->addItem(QString::fromStdString(c.name));
    folder_ = new FolderPicker(QString::fromStdString(settings.downloadDir));
    dir_ = folder_->edit();
    dir_->setText(QString::fromStdString(prefill.dir.empty() ? settings.downloadDir : prefill.dir));
    auto* where = new QGridLayout;
    where->setHorizontalSpacing(12);
    where->setVerticalSpacing(4);
    where->setColumnStretch(0, 3);
    where->setColumnStretch(1, 1);
    where->addWidget(caption(tr("SAVE TO")), 0, 0);
    where->addWidget(caption(tr("CATEGORY")), 0, 1);
    where->addWidget(folder_, 1, 0);
    where->addWidget(category_, 1, 1);

    // The one line for anything that goes wrong; reserved from the start.
    problem_ = new ElidedLabel(Qt::ElideRight);
    problem_->setFixedHeight(20);
    problem_->setProperty("error", true);

    // ---- advanced, folded away ----
    advancedToggle_ = new QToolButton;
    advancedToggle_->setObjectName(QStringLiteral("footerButton"));
    advancedToggle_->setText(tr("Advanced"));
    advancedToggle_->setIcon(icon(Icon::ChevronDown));
    advancedToggle_->setIconSize(QSize(16, 16));
    advancedToggle_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    advancedToggle_->setCheckable(true);
    advancedToggle_->setCursor(Qt::PointingHandCursor);
    advanced_ = new QWidget;
    auto* advForm = new QFormLayout(advanced_);
    advForm->setContentsMargins(0, 4, 0, 0);
    conns_ = new QSpinBox;
    conns_->setRange(1, 32);
    conns_->setValue(prefill.connections > 0 ? prefill.connections : settings.connections);
    referrer_ = new QLineEdit(QString::fromStdString(prefill.referrer));
    cookies_ = new QLineEdit(QString::fromStdString(prefill.cookies));
    user_ = new QLineEdit(QString::fromStdString(prefill.username));
    pass_ = new QLineEdit(QString::fromStdString(prefill.password));
    pass_->setEchoMode(QLineEdit::Password);
    checksum_ = new QLineEdit(QString::fromStdString(prefill.checksum));
    checksum_->setPlaceholderText(tr("optional, e.g. sha256:… (MD5, SHA-1, SHA-256, SHA-512)"));
    advForm->addRow(tr("Connections:"), conns_);
    advForm->addRow(tr("Referrer:"), referrer_);
    advForm->addRow(tr("Cookies:"), cookies_);
    advForm->addRow(tr("User name:"), user_);
    advForm->addRow(tr("Password:"), pass_);
    advForm->addRow(tr("Checksum:"), checksum_);
    advanced_->hide();
    connect(advancedToggle_, &QToolButton::toggled, this, [this](bool on) {
        advancedToggle_->setIcon(icon(on ? Icon::ChevronUp : Icon::ChevronDown));
        advanced_->setVisible(on);
        QTimer::singleShot(0, this, [this] { resize(width(), minimumSizeHint().height()); });
    });

    // ---- buttons ----
    auto* cancel = new QPushButton(tr("Cancel"));
    cancel->setFlat(true);
    auto* later = new QPushButton(tr("Download later"));
    later->setIcon(icon(Icon::Clock));
    auto* go = new QPushButton(tr("Download"));
    go->setProperty("primary", true);
    go->setIcon(icon(Icon::Download, true));
    go->setDefault(true);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(later, &QPushButton::clicked, this, [this] { tryAccept(false); });
    connect(go, &QPushButton::clicked, this, [this] { tryAccept(true); });
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    buttons->addWidget(advancedToggle_);
    buttons->addStretch(1);
    buttons->addWidget(cancel);
    buttons->addWidget(later);
    buttons->addWidget(go);

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(22, 20, 22, 18);
    lay->setSpacing(12);
    lay->addWidget(caption(tr("ADDRESS")));
    lay->addWidget(url_);
    lay->addWidget(card);
    lay->addLayout(where);
    lay->addWidget(problem_);
    lay->addWidget(advanced_);
    lay->addLayout(buttons);

    connect(folder_, &FolderPicker::chosen, this, [this] { dirPinned_ = true; });  // a folder picked by hand stays
    connect(category_, &QComboBox::currentIndexChanged, this, &AddDownloadDialog::updateDirFromCategory);
    connect(category_, &QComboBox::activated, this, [this] {  // the user picked one: that wins
        dirPinned_ = false;
        updateDirFromCategory();
    });
    connect(url_, &QLineEdit::editingFinished, this, &AddDownloadDialog::probeUrl);

    if (!prefill.fileName.empty())
        if (const Category* c = settings.categoryFor(prefill.fileName))
            category_->setCurrentText(QString::fromStdString(c->name));
    resume_->setText(tr("Checking…"));
    host_->hide();
    if (!prefill.url.empty()) probeUrl();
    else {
        size_->setText(QStringLiteral("–"));
        resume_->setText(tr("Waiting for a link"));
    }
}

void AddDownloadDialog::showProblem(const QString& text) {
    problem_->setText(text);
}

void AddDownloadDialog::tryAccept(bool startNow) {
    problem_->setText(QString());
    if (!Url::parse(url_->text().toStdString())) return showProblem(tr("Please enter a valid address."));
    if (!checksum_->text().trimmed().isEmpty() && !parseChecksum(checksum_->text().toStdString()))
        return showProblem(tr("The checksum isn't an MD5, SHA-1, SHA-256 or SHA-512 hex digest."));
    startNow_ = startNow;
    accept();
}

void AddDownloadDialog::updateDirFromCategory() {
    if (dirPinned_) return;
    int i = category_->currentIndex();
    if (i <= 0 || !settings_.useCategories) {
        dir_->setText(QString::fromStdString(settings_.downloadDir));
        return;
    }
    const auto& c = settings_.categories[i - 1];
    std::filesystem::path f(c.folder);
    auto dir = f.is_absolute() ? f : std::filesystem::path(settings_.downloadDir) / f;
    dir_->setText(QString::fromStdString(dir.string()));
}

void AddDownloadDialog::probeUrl() {
    QString url = url_->text().trimmed();
    if (url == probedUrl_ || !Url::parse(url.toStdString())) return;
    probedUrl_ = url;
    size_->setText(tr("Checking…"));
    resume_->setText(tr("Checking…"));
    problem_->setText(QString());
    DownloadRequest req = request();
    QPointer<AddDownloadDialog> self(this);
    std::string ua = settings_.userAgent, proxy = settings_.proxy;
    std::thread([self, req, ua, proxy, url] {
        ProbeResult r = probe(req, ua, proxy);
        QMetaObject::invokeMethod(qApp, [self, r, url] {
            if (self) self->onProbed(url, r);
        }, Qt::QueuedConnection);
    }).detach();
}

void AddDownloadDialog::onProbed(const QString& url, const ProbeResult& r) {
    if (url != url_->text().trimmed()) return;  // URL changed meanwhile
    if (!r.ok) {
        size_->setText(QStringLiteral("–"));
        resume_->setText(tr("Not reachable"));
        host_->hide();
        return showProblem(tr("Cannot reach the server: %1").arg(QString::fromStdString(r.error)));
    }
    size_->setText(r.size > 0 ? humanSize(double(r.size)) : tr("size unknown"));
    resume_->setText(r.resumable ? tr("Resumable") : tr("Single connection"));
    QString where = QString::fromStdString(r.contentType).section(u';', 0, 0);
    host_->setText(where);
    host_->setVisible(!where.isEmpty());
    if (name_->text().isEmpty()) {
        name_->setText(QString::fromStdString(r.fileName));
        badge_->setFileName(name_->text());
    }
    if (const Category* c = settings_.categoryFor(r.fileName)) category_->setCurrentText(QString::fromStdString(c->name));
}

void AddDownloadDialog::setRecentFolders(const QStringList& folders) { folder_->setRecentFolders(folders); }

bool AddDownloadDialog::dirChanged() const {
    auto name = name_->text().trimmed().toStdString();
    return dir_->text().trimmed().toStdString() != settings_.dirFor(name).string();
}

void AddDownloadDialog::setPreferredDir(const std::string& dir) {
    if (dir.empty()) return;
    dir_->setText(QString::fromStdString(dir));
    dirPinned_ = true;
}

DownloadRequest AddDownloadDialog::request() const {
    DownloadRequest r = base_;
    r.url = url_->text().trimmed().toStdString();
    r.fileName = name_->text().trimmed().toStdString();
    r.dir = dir_->text().trimmed().toStdString();
    r.connections = conns_->value();
    r.referrer = referrer_->text().trimmed().toStdString();
    r.cookies = cookies_->text().trimmed().toStdString();
    r.username = user_->text().toStdString();
    r.password = pass_->text().toStdString();
    r.checksum = checksum_->text().trimmed().toStdString();
    return r;
}

}  // namespace fdl
