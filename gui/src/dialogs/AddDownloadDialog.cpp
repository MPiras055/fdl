#include "fdl/gui/dialogs/AddDownloadDialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QApplication>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <thread>

#include "fdl/gui/app/Format.hpp"
#include "fdl/gui/ui/FolderPicker.hpp"
#include "fdl/util/Checksum.hpp"
#include "fdl/net/Url.hpp"

namespace fdl {

AddDownloadDialog::AddDownloadDialog(const Settings& settings, const DownloadRequest& prefill, QWidget* parent)
    : QDialog(parent), settings_(settings), base_(prefill) {
    setWindowTitle(tr("Add download"));
    resize(560, 0);

    url_ = new QLineEdit(QString::fromStdString(prefill.url));
    name_ = new QLineEdit(QString::fromStdString(prefill.fileName));
    name_->setPlaceholderText(tr("automatic"));
    connect(name_, &QLineEdit::textEdited, this, [this] { renamed_ = !name_->text().trimmed().isEmpty(); });
    category_ = new QComboBox;
    category_->addItem(tr("General"));
    for (const auto& c : settings.categories) category_->addItem(QString::fromStdString(c.name));
    folder_ = new FolderPicker(QString::fromStdString(settings.downloadDir));
    dir_ = folder_->edit();
    dir_->setText(QString::fromStdString(prefill.dir.empty() ? settings.downloadDir : prefill.dir));
    info_ = new QLabel;
    info_->setWordWrap(true);
    startNow_ = new QCheckBox(tr("Start download now"));
    startNow_->setChecked(true);

    auto* form = new QFormLayout;
    form->addRow(tr("URL:"), url_);
    form->addRow(tr("Category:"), category_);
    form->addRow(tr("Save to:"), folder_);
    form->addRow(tr("File name:"), name_);
    form->addRow(QString(), info_);

    auto* adv = new QGroupBox(tr("Advanced"));
    adv->setCheckable(true);
    adv->setChecked(false);
    auto* advForm = new QFormLayout(adv);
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
    // Collapse/expand content with the checkbox.
    auto toggleAdv = [adv](bool on) {
        for (auto* w : adv->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) w->setVisible(on);
    };
    connect(adv, &QGroupBox::toggled, this, toggleAdv);
    toggleAdv(false);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Download"));
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (!Url::parse(url_->text().toStdString())) return info_->setText(tr("<b>Please enter a valid URL.</b>"));
        if (!checksum_->text().trimmed().isEmpty() && !parseChecksum(checksum_->text().toStdString()))
            return info_->setText(tr("<b>The checksum isn't an MD5, SHA-1, SHA-256 or SHA-512 hex digest.</b>"));
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addWidget(adv);
    lay->addWidget(startNow_);
    lay->addWidget(buttons);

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
    if (!prefill.url.empty()) probeUrl();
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
    info_->setText(tr("Checking…"));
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
        info_->setText(tr("Cannot reach server: %1").arg(QString::fromStdString(r.error)));
        return;
    }
    info_->setText(tr("Size: %1 · Resume: %2 · %3")
                       .arg(humanSize(double(r.size)), r.resumable ? tr("yes") : tr("no"),
                            QString::fromStdString(r.contentType)));
    if (name_->text().isEmpty()) name_->setText(QString::fromStdString(r.fileName));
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

bool AddDownloadDialog::startNow() const { return startNow_->isChecked(); }

}  // namespace fdl
