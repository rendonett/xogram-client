// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/updater/xogram_updater.h"

#if defined(__has_include)
#if __has_include("xogram_release_version.h")
#include "xogram_release_version.h"
#endif
#endif

#include "core/application.h"
#include "core/version.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtGui/QPainterPath>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <memory>
#include <vector>

namespace Xogram::Updater {
namespace {

constexpr auto kRepoSlug = "rendonett/xogram";
constexpr auto kStartupCheckDelayMs = 12 * 1000;
constexpr auto kPeriodicCheckMs = 6 * 60 * 60 * 1000;
constexpr auto kNetworkTimeoutMs = 30 * 1000;

[[nodiscard]] QString ConfigPath() {
	return cWorkingDir() + u"xogram/updater.json"_q;
}

[[nodiscard]] QString UpdateCacheDir() {
	const auto base = QStandardPaths::writableLocation(
		QStandardPaths::CacheLocation);
	if (!base.isEmpty()) {
		return QDir::cleanPath(base + u"/xogram-updater"_q);
	}
	return QDir::cleanPath(cWorkingDir() + u"xogram/updater_cache"_q);
}

[[nodiscard]] bool IsDirWritable(const QString &dirPath) {
	if (dirPath.isEmpty()) {
		return false;
	}
	QDir dir(dirPath);
	if (!dir.exists()) {
		return false;
	}
	const auto probePath = dir.filePath(
		u".xogram_write_probe_%1"_q.arg(QCoreApplication::applicationPid()));
	QFile probe(probePath);
	if (!probe.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		return false;
	}
	probe.close();
	(void)QFile::remove(probePath);
	return true;
}

[[nodiscard]] QString LocalInstallRoot() {
	return QDir::cleanPath(QDir::homePath() + u"/.local/share/xogram-app"_q);
}

[[nodiscard]] QString LocalInstallBackupRoot() {
	return QDir::cleanPath(
		QDir::homePath() + u"/.local/share/xogram-app-backup"_q);
}

[[nodiscard]] QString LocalInstallLauncher() {
	return QDir::cleanPath(QDir::homePath() + u"/.local/bin/xogram"_q);
}

[[nodiscard]] QString CurrentAppImagePath() {
	const auto raw = qEnvironmentVariable("APPIMAGE").trimmed();
	if (raw.isEmpty()) {
		return QString();
	}
	const auto clean = QDir::cleanPath(raw);
	return QFileInfo::exists(clean) ? clean : QString();
}

[[nodiscard]] InstallKind DetectInstallKind() {
#ifdef Q_OS_WIN
	const auto appDir = QDir::cleanPath(QCoreApplication::applicationDirPath());
	if (IsDirWritable(appDir)) {
		return InstallKind::WindowsPortable;
	}
	return InstallKind::ManualDownload;
#elif defined(Q_OS_LINUX)
	const auto appImage = CurrentAppImagePath();
	if (!appImage.isEmpty()) {
		const auto parentDir = QFileInfo(appImage).absolutePath();
		if (IsDirWritable(parentDir)) {
			return InstallKind::LinuxAppImage;
		}
		return InstallKind::ManualDownload;
	}
	const auto appDir = QDir::cleanPath(QCoreApplication::applicationDirPath());
	const auto localRoot = LocalInstallRoot();
	if (appDir == localRoot || appDir.startsWith(localRoot + u"/"_q)) {
		const auto shareDir = QFileInfo(localRoot).absolutePath();
		if (IsDirWritable(shareDir)) {
			return InstallKind::LinuxLocalInstall;
		}
	}
	if (appDir.startsWith(u"/usr/"_q) || appDir == u"/usr"_q
		|| appDir.startsWith(u"/opt/"_q)) {
		return InstallKind::LinuxSystemPackage;
	}
	return InstallKind::ManualDownload;
#else
	return InstallKind::ManualDownload;
#endif
}

[[nodiscard]] QString BackupDirForKind(InstallKind kind) {
	switch (kind) {
	case InstallKind::WindowsPortable:
		return QDir::cleanPath(
			QCoreApplication::applicationDirPath() + u"/_xogram_backup"_q);
	case InstallKind::LinuxAppImage: {
		const auto appImage = CurrentAppImagePath();
		if (appImage.isEmpty()) {
			return QString();
		}
		return QDir::cleanPath(
			QFileInfo(appImage).absolutePath() + u"/.xogram-backup"_q);
	}
	case InstallKind::LinuxLocalInstall:
		return LocalInstallBackupRoot();
	case InstallKind::LinuxSystemPackage:
	case InstallKind::ManualDownload:
		return QString();
	}
	return QString();
}

[[nodiscard]] qint64 ComputeDirectorySize(const QString &path) {
	QFileInfo rootInfo(path);
	if (!rootInfo.exists()) {
		return 0;
	}
	if (rootInfo.isFile()) {
		return rootInfo.size();
	}
	qint64 total = 0;
	QDirIterator it(
		path,
		QDir::Files | QDir::Hidden | QDir::System,
		QDirIterator::Subdirectories);
	while (it.hasNext()) {
		(void)it.next();
		const auto info = it.fileInfo();
		if (!info.isSymLink()) {
			total += info.size();
		}
	}
	return total;
}

[[nodiscard]] QString FormatBytes(qint64 bytes) {
	if (bytes <= 0) {
		return u"0 B"_q;
	}
	if (bytes < 1024) {
		return u"%1 B"_q.arg(bytes);
	}
	if (bytes < 1024 * 1024) {
		return u"%1 KB"_q.arg(bytes / 1024.0, 0, 'f', 1);
	}
	return u"%1 MB"_q.arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
}

[[nodiscard]] QString FormatDateTime(qint64 epochSecs) {
	if (epochSecs <= 0) {
		return u"Никогда"_q;
	}
	return QDateTime::fromSecsSinceEpoch(epochSecs)
		.toLocalTime()
		.toString(u"dd.MM.yyyy HH:mm"_q);
}

[[nodiscard]] QString NormalizeVersion(QString raw) {
	auto v = raw.trimmed();
	while (v.startsWith(u'v') || v.startsWith(u'V')) {
		v.remove(0, 1);
	}
	return v;
}

[[nodiscard]] std::vector<int> ParseVersionParts(const QString &raw) {
	const auto clean = NormalizeVersion(raw);
	std::vector<int> parts;
	const auto rx = QRegularExpression(u"(\\d+)"_q);
	auto it = rx.globalMatch(clean);
	while (it.hasNext() && parts.size() < 6) {
		const auto match = it.next();
		parts.push_back(match.captured(1).toInt());
	}
	while (parts.size() < 4) {
		parts.push_back(0);
	}
	return parts;
}

[[nodiscard]] bool WriteUtf8File(
		const QString &path,
		const QString &content,
		bool withUtf8Bom,
		bool executable) {
	(void)QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		return false;
	}
	if (withUtf8Bom) {
		const char bom[3] = { '\xEF', '\xBB', '\xBF' };
		if (file.write(bom, 3) != 3) {
			return false;
		}
	}
	const auto utf8 = content.toUtf8();
	if (file.write(utf8) != utf8.size()) {
		return false;
	}
	if (!file.commit()) {
		return false;
	}
	if (executable) {
		QFile f(path);
		(void)f.setPermissions(
			f.permissions()
			| QFileDevice::ExeOwner
			| QFileDevice::ExeGroup
			| QFileDevice::ExeOther);
	}
	return true;
}

[[nodiscard]] QString PsQuote(QString value) {
	value.replace(u"'"_q, u"''"_q);
	return u"'"_q + value + u"'"_q;
}

[[nodiscard]] QString ShQuote(QString value) {
	value.replace(u"'"_q, u"'\\''"_q);
	return u"'"_q + value + u"'"_q;
}

[[nodiscard]] QString ParseExpectedSha256(
		const QString &sumsText,
		const QString &assetName) {
	const auto lines = sumsText.split(u'\n');
	for (const auto &rawLine : lines) {
		const auto line = rawLine.trimmed();
		if (line.isEmpty() || line.startsWith(u'#')) {
			continue;
		}
		const auto rx = QRegularExpression(
			u"^([0-9a-fA-F]{64})\\s+\\*?(.+)$"_q);
		const auto m = rx.match(line);
		if (!m.hasMatch()) {
			continue;
		}
		const auto hash = m.captured(1).toLower();
		const auto name = QFileInfo(m.captured(2).trimmed()).fileName();
		if (name.compare(assetName, Qt::CaseInsensitive) == 0) {
			return hash;
		}
	}
	return QString();
}

[[nodiscard]] QString FindBundledPythonExe() {
	const auto appDir = QDir::cleanPath(QCoreApplication::applicationDirPath());
	const QStringList candidates = {
		appDir + u"/python_home/python.exe"_q,
		appDir + u"/python_home/bin/python3"_q,
	};
	for (const auto &path : candidates) {
		if (QFileInfo::exists(path)) {
			return path;
		}
	}
	return QString();
}

[[nodiscard]] QString ResolveWindowsStagingRoot(const QString &stagingDir) {
	if (QFileInfo::exists(stagingDir + u"/xogram.exe"_q)) {
		return stagingDir;
	}
	QDir dir(stagingDir);
	const auto entries = dir.entryInfoList(
		QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot);
	if (entries.size() == 1 && entries.first().isDir()) {
		const auto nested = entries.first().absoluteFilePath();
		if (QFileInfo::exists(nested + u"/xogram.exe"_q)) {
			return nested;
		}
	}
	return stagingDir;
}

class ProgressBarWidget final : public Ui::RpWidget {
public:
	explicit ProgressBarWidget(QWidget *parent) : RpWidget(parent) {
		resize(width(), 8);
	}

	void setProgress(double value) {
		const auto clamped = std::clamp(value, 0.0, 1.0);
		if (std::abs(_progress - clamped) > 0.001) {
			_progress = clamped;
			update();
		}
	}

protected:
	int resizeGetHeight(int newWidth) override {
		return 8;
	}

	void paintEvent(QPaintEvent *) override {
		auto p = QPainter(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const auto r = QRectF(rect());
		const auto rad = r.height() * 0.5;
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver->c);
		p.drawRoundedRect(r, rad, rad);
		if (_progress > 0.0) {
			const auto w = std::max(r.height(), r.width() * _progress);
			p.setBrush(st::activeButtonBg->c);
			p.drawRoundedRect(
				QRectF(r.left(), r.top(), std::min(r.width(), w), r.height()),
				rad,
				rad);
		}
	}

private:
	double _progress = 0.0;
};

class Engine final : public QObject {
public:
	Engine() {
		_snap.kind = DetectInstallKind();
		_snap.currentVersion = CurrentVersion();
		loadConfig();
		_snap.backup = inspectBackupInternal();

		_net = new QNetworkAccessManager(this);

		_periodicTimer = new QTimer(this);
		_periodicTimer->setInterval(kPeriodicCheckMs);
		connect(_periodicTimer, &QTimer::timeout, this, [this] {
			if (_snap.autoCheck) {
				checkNow(false);
			}
		});
	}

	~Engine() override {
		cancelActiveNetwork();
		if (_extractProc) {
			_extractProc->kill();
			_extractProc->waitForFinished(1000);
			_extractProc = nullptr;
		}
	}

	void start() {
		if (_started) {
			return;
		}
		_started = true;
		_snap.backup = inspectBackupInternal();
		if (_snap.autoCheck) {
			QTimer::singleShot(kStartupCheckDelayMs, this, [this] {
				if (_snap.autoCheck) {
					checkNow(false);
				}
			});
			_periodicTimer->start();
		}
	}

	[[nodiscard]] Snapshot snapshot() const {
		return _snap;
	}

	[[nodiscard]] rpl::producer<> changes() const {
		return _changes.events();
	}

	void setAutoCheck(bool enabled) {
		if (_snap.autoCheck == enabled) {
			return;
		}
		_snap.autoCheck = enabled;
		if (enabled && _started) {
			_periodicTimer->start();
		} else {
			_periodicTimer->stop();
		}
		saveConfig();
		notify();
	}

	void setIncludePreRelease(bool enabled) {
		if (_snap.includePreRelease == enabled) {
			return;
		}
		_snap.includePreRelease = enabled;
		saveConfig();
		notify();
	}

	void skipCurrentUpdate() {
		if (_snap.release.version.isEmpty()) {
			return;
		}
		_snap.skippedVersion = _snap.release.version;
		saveConfig();
		notify();
	}

	void clearSkippedVersion() {
		if (_snap.skippedVersion.isEmpty()) {
			return;
		}
		_snap.skippedVersion.clear();
		saveConfig();
		notify();
	}

	void checkNow(bool userInitiated) {
		if (_snap.state == State::Checking
			|| _snap.state == State::Downloading
			|| _snap.state == State::Verifying
			|| _snap.state == State::Preparing) {
			return;
		}
		cancelActiveNetwork();

		_userInitiatedCheck = userInitiated;
		_snap.state = State::Checking;
		_snap.errorMessage.clear();
		_snap.statusMessage = u"Проверяем релизы на GitHub…"_q;
		_snap.backup = inspectBackupInternal();
		notify();

		const auto urlStr = _snap.includePreRelease
			? u"https://api.github.com/repos/%1/releases?per_page=8"_q
				.arg(QString::fromLatin1(kRepoSlug))
			: u"https://api.github.com/repos/%1/releases/latest"_q
				.arg(QString::fromLatin1(kRepoSlug));
		QNetworkRequest req{ QUrl(urlStr) };
		req.setRawHeader(
			"User-Agent",
			("xogram-desktop/" + _snap.currentVersion.toUtf8()));
		req.setRawHeader("Accept", "application/vnd.github+json");
		req.setAttribute(
			QNetworkRequest::RedirectPolicyAttribute,
			QNetworkRequest::NoLessSafeRedirectPolicy);
		req.setTransferTimeout(kNetworkTimeoutMs);

		auto *reply = _net->get(req);
		_checkReply = reply;
		connect(reply, &QNetworkReply::finished, this, [this, reply] {
			handleCheckReply(reply);
		});
	}

	void startDownloadAndInstall() {
		if (!_snap.supportsInAppUpdate()) {
			return;
		}
		if (_snap.release.assetUrl.isEmpty() || _snap.release.assetName.isEmpty()) {
			failWith(u"В релизе не найден подходящий файл для вашей ОС."_q);
			return;
		}
		if (_snap.state == State::Downloading
			|| _snap.state == State::Verifying
			|| _snap.state == State::Preparing) {
			return;
		}
		cancelActiveNetwork();

		_snap.state = State::Downloading;
		_snap.errorMessage.clear();
		_snap.downloadedBytes = 0;
		_snap.totalBytes = _snap.release.assetSize;
		_snap.statusMessage = u"Загружаем контрольные суммы (SHA256SUMS.txt)…"_q;
		_expectedSha256.clear();
		notify();

		if (!_snap.release.sumsUrl.isEmpty()) {
			QNetworkRequest req{ QUrl(_snap.release.sumsUrl) };
			req.setRawHeader(
				"User-Agent",
				("xogram-desktop/" + _snap.currentVersion.toUtf8()));
			req.setAttribute(
				QNetworkRequest::RedirectPolicyAttribute,
				QNetworkRequest::NoLessSafeRedirectPolicy);
			req.setTransferTimeout(kNetworkTimeoutMs);
			auto *reply = _net->get(req);
			_sumsReply = reply;
			connect(reply, &QNetworkReply::finished, this, [this, reply] {
				if (_sumsReply == reply) {
					_sumsReply = nullptr;
				}
				const auto err = reply->error();
				const auto data = reply->readAll();
				reply->deleteLater();
				if (err == QNetworkReply::OperationCanceledError) {
					return;
				}
				if (err == QNetworkReply::NoError && !data.isEmpty()) {
					_expectedSha256 = ParseExpectedSha256(
						QString::fromUtf8(data),
						_snap.release.assetName);
				}
				beginAssetDownload();
			});
		} else {
			beginAssetDownload();
		}
	}

	void cancelDownload() {
		cancelActiveNetwork();
		if (_extractProc) {
			_extractProc->kill();
			_extractProc->waitForFinished(1000);
			_extractProc = nullptr;
		}
		if (!_downloadedPath.isEmpty()) {
			(void)QFile::remove(_downloadedPath);
			_downloadedPath.clear();
		}
		_snap.state = !_snap.release.version.isEmpty()
			&& CompareVersions(_snap.release.version, _snap.currentVersion) > 0
			? State::Available
			: State::Idle;
		_snap.downloadedBytes = 0;
		_snap.statusMessage.clear();
		_snap.errorMessage.clear();
		notify();
	}

	[[nodiscard]] BackupInfo inspectBackupInternal() const {
		BackupInfo info;
		const auto dir = BackupDirForKind(_snap.kind);
		if (dir.isEmpty() || !QDir(dir).exists()) {
			return info;
		}
		const auto metaPath = dir + u"/meta.json"_q;
		QFile metaFile(metaPath);
		if (!metaFile.open(QIODevice::ReadOnly)) {
			return info;
		}
		const auto doc = QJsonDocument::fromJson(metaFile.readAll());
		if (!doc.isObject()) {
			return info;
		}
		const auto obj = doc.object();
#ifdef Q_OS_WIN
		const auto rollback = dir + u"/rollback.cmd"_q;
#else
		const auto rollback = dir + u"/rollback.sh"_q;
#endif
		if (!QFileInfo::exists(rollback)) {
			return info;
		}
		info.exists = true;
		info.backupDir = dir;
		info.rollbackScript = rollback;
		info.version = obj.value(u"version"_q).toString();
		info.replacedBy = obj.value(u"replacedBy"_q).toString();
		info.createdAt = obj.value(u"createdAt"_q).toString();
		info.sizeBytes = static_cast<qint64>(
			obj.value(u"sizeBytes"_q).toDouble(0));
		if (info.sizeBytes <= 0) {
			info.sizeBytes = ComputeDirectorySize(dir);
		}
		return info;
	}

	bool triggerRollback(QString *errorOut) {
		const auto backup = inspectBackupInternal();
		if (!backup.exists || !QFileInfo::exists(backup.rollbackScript)) {
			if (errorOut) {
				*errorOut = u"Резервная копия для отката не найдена."_q;
			}
			return false;
		}
		const auto pidStr = QString::number(QCoreApplication::applicationPid());
		bool launched = false;
#ifdef Q_OS_WIN
		const auto psScript = backup.backupDir + u"/rollback.ps1"_q;
		if (QFileInfo::exists(psScript)) {
			launched = QProcess::startDetached(
				u"powershell.exe"_q,
				{
					u"-NoProfile"_q,
					u"-ExecutionPolicy"_q, u"Bypass"_q,
					u"-WindowStyle"_q, u"Hidden"_q,
					u"-File"_q, psScript,
					u"-WaitPid"_q, pidStr,
				},
				QDir::tempPath());
		} else {
			launched = QProcess::startDetached(
				u"cmd.exe"_q,
				{ u"/C"_q, backup.rollbackScript, pidStr },
				QDir::tempPath());
		}
#else
		launched = QProcess::startDetached(
			u"/bin/bash"_q,
			{ backup.rollbackScript, pidStr },
			QDir::tempPath());
#endif
		if (!launched) {
			if (errorOut) {
				*errorOut = u"Не удалось запустить скрипт отката."_q;
			}
			return false;
		}
		QTimer::singleShot(150, [] { Core::Quit(); });
		return true;
	}

	bool removeBackup(QString *errorOut) {
		const auto backup = inspectBackupInternal();
		if (!backup.exists || backup.backupDir.isEmpty()) {
			_snap.backup = BackupInfo();
			notify();
			return true;
		}
		QDir dir(backup.backupDir);
		if (!dir.removeRecursively()) {
			if (errorOut) {
				*errorOut = u"Не удалось удалить папку бэкапа: %1"_q
					.arg(backup.backupDir);
			}
			return false;
		}
		_snap.backup = BackupInfo();
		notify();
		return true;
	}

private:
	void notify() {
		_changes.fire({});
	}

	void failWith(const QString &msg) {
		_snap.state = State::Error;
		_snap.errorMessage = msg;
		_snap.statusMessage.clear();
		notify();
	}

	void cancelActiveNetwork() {
		if (_checkReply) {
			_checkReply->abort();
			_checkReply = nullptr;
		}
		if (_sumsReply) {
			_sumsReply->abort();
			_sumsReply = nullptr;
		}
		if (_downloadReply) {
			_downloadReply->abort();
			_downloadReply = nullptr;
		}
		if (_downloadFile) {
			_downloadFile->close();
			_downloadFile.reset();
		}
		_hasher.reset();
	}

	void loadConfig() {
		QFile f(ConfigPath());
		if (!f.open(QIODevice::ReadOnly)) {
			return;
		}
		const auto doc = QJsonDocument::fromJson(f.readAll());
		if (!doc.isObject()) {
			return;
		}
		const auto obj = doc.object();
		_snap.autoCheck = obj.value(u"autoCheck"_q).toBool(true);
		_snap.includePreRelease = obj.value(u"includePreRelease"_q).toBool(false);
		_snap.skippedVersion = obj.value(u"skippedVersion"_q).toString();
		_snap.lastCheckEpoch = static_cast<qint64>(
			obj.value(u"lastCheckEpoch"_q).toDouble(0));
	}

	void saveConfig() const {
		(void)QDir().mkpath(cWorkingDir() + u"xogram"_q);
		QJsonObject obj;
		obj[u"autoCheck"_q] = _snap.autoCheck;
		obj[u"includePreRelease"_q] = _snap.includePreRelease;
		obj[u"skippedVersion"_q] = _snap.skippedVersion;
		obj[u"lastCheckEpoch"_q] = static_cast<double>(_snap.lastCheckEpoch);
		QSaveFile f(ConfigPath());
		if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			(void)f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
			(void)f.commit();
		}
	}

	void handleCheckReply(QNetworkReply *reply) {
		if (_checkReply == reply) {
			_checkReply = nullptr;
		}
		const auto err = reply->error();
		const auto httpStatus = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const auto body = reply->readAll();
		const auto errStr = reply->errorString();
		reply->deleteLater();

		if (err == QNetworkReply::OperationCanceledError) {
			return;
		}

		_snap.lastCheckEpoch = QDateTime::currentSecsSinceEpoch();
		saveConfig();

		if (httpStatus == 404) {
			_snap.state = State::UpToDate;
			_snap.statusMessage = u"Публичных релизов пока нет — установлена актуальная сборка."_q;
			_snap.errorMessage.clear();
			notify();
			return;
		}
		if (err != QNetworkReply::NoError || httpStatus < 200 || httpStatus >= 300) {
			if (_userInitiatedCheck) {
				failWith(u"Не удалось проверить GitHub (HTTP %1): %2"_q
					.arg(httpStatus)
					.arg(errStr));
			} else {
				_snap.state = State::Idle;
				_snap.statusMessage.clear();
				notify();
			}
			return;
		}

		const auto doc = QJsonDocument::fromJson(body);
		QJsonObject relObj;
		if (doc.isObject()) {
			relObj = doc.object();
		} else if (doc.isArray()) {
			const auto arr = doc.array();
			for (const auto &v : arr) {
				const auto obj = v.toObject();
				if (obj.value(u"draft"_q).toBool()) {
					continue;
				}
				if (!_snap.includePreRelease
					&& obj.value(u"prerelease"_q).toBool()) {
					continue;
				}
				relObj = obj;
				break;
			}
		}

		if (relObj.isEmpty()) {
			_snap.state = State::UpToDate;
			_snap.statusMessage = u"Установлена актуальная версия xogram."_q;
			notify();
			return;
		}

		ReleaseInfo rel;
		rel.tag = relObj.value(u"tag_name"_q).toString().trimmed();
		rel.version = NormalizeVersion(rel.tag);
		rel.title = relObj.value(u"name"_q).toString().trimmed();
		rel.notes = relObj.value(u"body"_q).toString().trimmed();
		rel.htmlUrl = relObj.value(u"html_url"_q).toString().trimmed();
		rel.publishedAt = relObj.value(u"published_at"_q).toString().trimmed();
		rel.preRelease = relObj.value(u"prerelease"_q).toBool(false);

		const auto assets = relObj.value(u"assets"_q).toArray();
		for (const auto &av : assets) {
			const auto ao = av.toObject();
			const auto name = ao.value(u"name"_q).toString();
			const auto lower = name.toLower();
			const auto dlUrl = ao.value(u"browser_download_url"_q).toString();
			const auto sz = static_cast<qint64>(ao.value(u"size"_q).toDouble(0));
			if (lower == u"sha256sums.txt"_q) {
				rel.sumsUrl = dlUrl;
			} else if (lower.endsWith(u".pkg.tar.zst"_q)) {
				rel.aurPkgUrl = dlUrl;
			}
#ifdef Q_OS_WIN
			if (lower.endsWith(u".zip"_q)
				&& (lower.contains(u"windows"_q) || lower.contains(u"win64"_q))) {
				rel.assetName = name;
				rel.assetUrl = dlUrl;
				rel.assetSize = sz;
			}
#elif defined(Q_OS_LINUX)
			if (lower.endsWith(u".appimage"_q)
				&& (lower.contains(u"x86_64"_q) || lower.contains(u"linux"_q))) {
				rel.assetName = name;
				rel.assetUrl = dlUrl;
				rel.assetSize = sz;
			}
#endif
		}

		_snap.release = rel;
		if (!rel.version.isEmpty()
			&& CompareVersions(rel.version, _snap.currentVersion) > 0) {
			_snap.state = State::Available;
			_snap.statusMessage = u"Доступно обновление xogram v%1"_q
				.arg(rel.version);
		} else {
			_snap.state = State::UpToDate;
			_snap.statusMessage = u"У вас установлена актуальная версия (v%1)."_q
				.arg(_snap.currentVersion);
		}
		_snap.errorMessage.clear();
		notify();
	}

	void beginAssetDownload() {
		const auto cacheDir = UpdateCacheDir();
		(void)QDir().mkpath(cacheDir);
		_downloadedPath = QDir::cleanPath(
			cacheDir + u"/"_q + _snap.release.assetName);
		(void)QFile::remove(_downloadedPath);

		_downloadFile = std::make_unique<QFile>(_downloadedPath);
		if (!_downloadFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			_downloadFile.reset();
			failWith(u"Не удалось создать файл для загрузки: %1"_q
				.arg(_downloadedPath));
			return;
		}
		_hasher = std::make_unique<QCryptographicHash>(
			QCryptographicHash::Sha256);

		_snap.state = State::Downloading;
		_snap.downloadedBytes = 0;
		_snap.totalBytes = _snap.release.assetSize;
		_snap.statusMessage = u"Скачиваем %1…"_q.arg(_snap.release.assetName);
		notify();

		QNetworkRequest req{ QUrl(_snap.release.assetUrl) };
		req.setRawHeader(
			"User-Agent",
			("xogram-desktop/" + _snap.currentVersion.toUtf8()));
		req.setAttribute(
			QNetworkRequest::RedirectPolicyAttribute,
			QNetworkRequest::NoLessSafeRedirectPolicy);

		auto *reply = _net->get(req);
		_downloadReply = reply;
		_lastProgressNotifyMs = 0;

		connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
			if (!_downloadFile || !_hasher) {
				return;
			}
			const auto chunk = reply->readAll();
			if (!chunk.isEmpty()) {
				(void)_downloadFile->write(chunk);
				_hasher->addData(chunk);
			}
		});
		connect(
			reply,
			&QNetworkReply::downloadProgress,
			this,
			[this](qint64 received, qint64 total) {
				_snap.downloadedBytes = received;
				if (total > 0) {
					_snap.totalBytes = total;
				}
				const auto now = QDateTime::currentMSecsSinceEpoch();
				if (now - _lastProgressNotifyMs >= 180
					|| (total > 0 && received >= total)) {
					_lastProgressNotifyMs = now;
					notify();
				}
			});
		connect(reply, &QNetworkReply::finished, this, [this, reply] {
			handleDownloadFinished(reply);
		});
	}

	void handleDownloadFinished(QNetworkReply *reply) {
		if (_downloadReply == reply) {
			_downloadReply = nullptr;
		}
		if (_downloadFile && _hasher) {
			const auto tail = reply->readAll();
			if (!tail.isEmpty()) {
				(void)_downloadFile->write(tail);
				_hasher->addData(tail);
			}
			_downloadFile->flush();
			_downloadFile->close();
			_downloadFile.reset();
		}

		const auto err = reply->error();
		const auto errStr = reply->errorString();
		reply->deleteLater();

		if (err == QNetworkReply::OperationCanceledError) {
			_hasher.reset();
			return;
		}
		if (err != QNetworkReply::NoError) {
			_hasher.reset();
			(void)QFile::remove(_downloadedPath);
			failWith(u"Ошибка загрузки обновления: %1"_q.arg(errStr));
			return;
		}

		_snap.state = State::Verifying;
		_snap.statusMessage = u"Проверяем контрольную сумму SHA256…"_q;
		notify();

		const auto actualHash = _hasher
			? QString::fromLatin1(_hasher->result().toHex()).toLower()
			: QString();
		_hasher.reset();

		if (!_expectedSha256.isEmpty() && actualHash != _expectedSha256) {
			(void)QFile::remove(_downloadedPath);
			failWith(
				u"Ошибка проверки целостности SHA256!\n"
				"Ожидалось: %1\nПолучено: %2\n"
				"Файл удалён из соображений безопасности."_q
					.arg(_expectedSha256.left(16) + u"…"_q)
					.arg(actualHash.left(16) + u"…"_q));
			return;
		}

		prepareAndStageUpdate();
	}

	void prepareAndStageUpdate() {
		_snap.state = State::Preparing;
		_snap.statusMessage = u"Распаковываем обновление и готовим бэкап…"_q;
		notify();

		switch (_snap.kind) {
		case InstallKind::WindowsPortable:
			prepareWindowsPortable();
			return;
		case InstallKind::LinuxAppImage:
			applyLinuxAppImage();
			return;
		case InstallKind::LinuxLocalInstall:
			prepareLinuxLocalInstall();
			return;
		case InstallKind::LinuxSystemPackage:
		case InstallKind::ManualDownload:
			failWith(u"Автоустановка не поддерживается для этого способа установки."_q);
			return;
		}
	}

	void prepareWindowsPortable() {
		const auto appDir = QDir::cleanPath(QCoreApplication::applicationDirPath());
		const auto stagingDir = appDir + u"/_xogram_update_staging"_q;
		QDir(stagingDir).removeRecursively();
		if (!QDir().mkpath(stagingDir)) {
			failWith(u"Не удалось создать временную папку: %1"_q.arg(stagingDir));
			return;
		}

		_extractProc = new QProcess(this);
		const auto pyExe = FindBundledPythonExe();
		if (!pyExe.isEmpty()) {
			const auto pyCode = u"import sys, zipfile; "
				"z=zipfile.ZipFile(sys.argv[1],'r'); "
				"z.extractall(sys.argv[2]); "
				"z.close()"_q;
			_extractProc->setProgram(pyExe);
			_extractProc->setArguments({
				u"-I"_q,
				u"-c"_q,
				pyCode,
				_downloadedPath,
				stagingDir,
			});
		} else {
			_extractProc->setProgram(u"powershell.exe"_q);
			_extractProc->setArguments({
				u"-NoProfile"_q,
				u"-ExecutionPolicy"_q, u"Bypass"_q,
				u"-Command"_q,
				u"Expand-Archive -LiteralPath %1 -DestinationPath %2 -Force"_q
					.arg(PsQuote(_downloadedPath))
					.arg(PsQuote(stagingDir)),
			});
		}

		connect(
			_extractProc,
			&QProcess::finished,
			this,
			[this, stagingDir](int exitCode, QProcess::ExitStatus exitStatus) {
				const auto stderrText = _extractProc
					? QString::fromUtf8(_extractProc->readAllStandardError()).trimmed()
					: QString();
				if (_extractProc) {
					_extractProc->deleteLater();
					_extractProc = nullptr;
				}
				if (exitStatus != QProcess::NormalExit || exitCode != 0) {
					QDir(stagingDir).removeRecursively();
					failWith(u"Не удалось распаковать архив обновления (код %1): %2"_q
						.arg(exitCode)
						.arg(stderrText.left(300)));
					return;
				}
				launchWindowsApplyScript(stagingDir);
			});
		_extractProc->start();
	}

	void launchWindowsApplyScript(const QString &stagingDir) {
		const auto appDir = QDir::cleanPath(QCoreApplication::applicationDirPath());
		const auto stagingRoot = ResolveWindowsStagingRoot(stagingDir);
		if (!QFileInfo::exists(stagingRoot + u"/xogram.exe"_q)) {
			QDir(stagingDir).removeRecursively();
			failWith(u"В распакованном архиве не найден xogram.exe."_q);
			return;
		}

		const auto backupDir = BackupDirForKind(InstallKind::WindowsPortable);
		const auto applyPs1 = QDir::cleanPath(
			UpdateCacheDir() + u"/apply_update.ps1"_q);
		const auto createdAt = QDateTime::currentDateTime()
			.toString(u"dd.MM.yyyy HH:mm"_q);

		// Standalone PowerShell rollback script written inside _xogram_backup/.
		// Works both when launched from xogram Settings AND when double-clicked via rollback.cmd!
		const auto rollbackPs1Body = uR"PS(param(
    [int]$WaitPid = 0
)
$ErrorActionPreference = 'Stop'
$BackupDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$AppDir = Split-Path -Parent $BackupDir
$MetaPath = Join-Path $BackupDir 'meta.json'

if ($WaitPid -gt 0) {
    for ($i = 0; $i -lt 30; $i++) {
        if (-not (Get-Process -Id $WaitPid -ErrorAction SilentlyContinue)) { break }
        Start-Sleep -Milliseconds 500
    }
}
Start-Sleep -Milliseconds 300

$Protected = @(
    'tdata', 'xogram', 'notes', 'dumps', 'log.txt', 'log_start0.txt',
    'debuglogs', '_xogram_backup', '_xogram_update_staging',
    'telegramforceportable', 'meta.json', 'rollback.ps1', 'rollback.cmd'
)

$Entries = @()
if (Test-Path -LiteralPath $MetaPath) {
    try {
        $meta = Get-Content -LiteralPath $MetaPath -Raw -Encoding UTF8 | ConvertFrom-Json
        if ($meta.entries) { $Entries = @($meta.entries) }
    } catch {}
}
if ($Entries.Count -eq 0) {
    $Entries = Get-ChildItem -LiteralPath $BackupDir -Force |
        Where-Object { $Protected -notcontains $_.Name.ToLowerInvariant() } |
        ForEach-Object { $_.Name }
}

foreach ($name in $Entries) {
    if ($Protected -contains $name.ToLowerInvariant()) { continue }
    $dst = Join-Path $AppDir $name
    $src = Join-Path $BackupDir $name
    if (Test-Path -LiteralPath $dst) {
        Remove-Item -LiteralPath $dst -Recurse -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path -LiteralPath $src) {
        Move-Item -LiteralPath $src -Destination $dst -Force
    }
}

if (Test-Path -LiteralPath $MetaPath) {
    Remove-Item -LiteralPath $MetaPath -Force -ErrorAction SilentlyContinue
}
$exe = Join-Path $AppDir 'xogram.exe'
if (Test-Path -LiteralPath $exe) {
    Start-Process -FilePath $exe -WorkingDirectory $AppDir
}
Start-Sleep -Milliseconds 600
try {
    Remove-Item -LiteralPath $BackupDir -Recurse -Force -ErrorAction SilentlyContinue
} catch {}
)PS"_q;

		const auto rollbackCmdBody = uR"CMD(@echo off
chcp 65001 >nul
echo Restoring previous xogram version from backup...
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0rollback.ps1" %*
)CMD"_q;

		const auto applyPs1Body = uR"PS(param(
    [int]$WaitPid = 0
)
$ErrorActionPreference = 'Stop'
$AppDir = __APP_DIR__
$StagingDir = __STAGING_DIR__
$StagingRoot = __STAGING_ROOT__
$BackupDir = __BACKUP_DIR__
$ZipPath = __ZIP_PATH__
$OldVersion = __OLD_VER__
$NewVersion = __NEW_VER__
$CreatedAt = __CREATED_AT__

if ($WaitPid -gt 0) {
    for ($i = 0; $i -lt 40; $i++) {
        if (-not (Get-Process -Id $WaitPid -ErrorAction SilentlyContinue)) { break }
        Start-Sleep -Milliseconds 500
    }
}
Start-Sleep -Milliseconds 400

$Protected = @(
    'tdata', 'xogram', 'notes', 'dumps', 'log.txt', 'log_start0.txt',
    'debuglogs', '_xogram_backup', '_xogram_update_staging',
    'telegramforceportable'
)

if (Test-Path -LiteralPath $BackupDir) {
    Remove-Item -LiteralPath $BackupDir -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $BackupDir | Out-Null

$Items = Get-ChildItem -LiteralPath $StagingRoot -Force |
    Where-Object { $Protected -notcontains $_.Name.ToLowerInvariant() }

function Move-WithRetry([string]$From, [string]$To) {
    for ($t = 0; $t -lt 6; $t++) {
        try {
            Move-Item -LiteralPath $From -Destination $To -Force
            return
        } catch {
            if ($t -eq 5) { throw }
            Start-Sleep -Milliseconds 500
        }
    }
}

$MovedEntries = New-Object System.Collections.Generic.List[string]
try {
    foreach ($item in $Items) {
        $name = $item.Name
        $curPath = Join-Path $AppDir $name
        $bakPath = Join-Path $BackupDir $name
        if (Test-Path -LiteralPath $curPath) {
            Move-WithRetry $curPath $bakPath
        }
        Move-WithRetry $item.FullName $curPath
        $MovedEntries.Add($name)
    }

    $bakSize = 0L
    Get-ChildItem -LiteralPath $BackupDir -Recurse -File -Force -ErrorAction SilentlyContinue |
        ForEach-Object { $bakSize += $_.Length }

    $metaObj = [ordered]@{
        version = $OldVersion
        replacedBy = $NewVersion
        createdAt = $CreatedAt
        sizeBytes = $bakSize
        entries = $MovedEntries
    }
    $metaJson = $metaObj | ConvertTo-Json -Depth 4
    [System.IO.File]::WriteAllText((Join-Path $BackupDir 'meta.json'), $metaJson, (New-Object System.Text.UTF8Encoding($false)))
    Copy-Item -LiteralPath __ROLLBACK_PS1_STAGE__ -Destination (Join-Path $BackupDir 'rollback.ps1') -Force
    Copy-Item -LiteralPath __ROLLBACK_CMD_STAGE__ -Destination (Join-Path $BackupDir 'rollback.cmd') -Force

    Remove-Item -LiteralPath $StagingDir -Recurse -Force -ErrorAction SilentlyContinue
    if (Test-Path -LiteralPath $ZipPath) {
        Remove-Item -LiteralPath $ZipPath -Force -ErrorAction SilentlyContinue
    }
    Remove-Item -LiteralPath __ROLLBACK_PS1_STAGE__ -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath __ROLLBACK_CMD_STAGE__ -Force -ErrorAction SilentlyContinue
} catch {
    # Auto-rollback if anything failed mid-swap!
    foreach ($name in $MovedEntries) {
        $curPath = Join-Path $AppDir $name
        $bakPath = Join-Path $BackupDir $name
        if (Test-Path -LiteralPath $curPath) {
            Remove-Item -LiteralPath $curPath -Recurse -Force -ErrorAction SilentlyContinue
        }
        if (Test-Path -LiteralPath $bakPath) {
            Move-Item -LiteralPath $bakPath -Destination $curPath -Force -ErrorAction SilentlyContinue
        }
    }
}

$exe = Join-Path $AppDir 'xogram.exe'
if (Test-Path -LiteralPath $exe) {
    Start-Process -FilePath $exe -WorkingDirectory $AppDir
}
Remove-Item -LiteralPath $MyInvocation.MyCommand.Path -Force -ErrorAction SilentlyContinue
)PS"_q;

		const auto rollbackPs1Stage = QDir::cleanPath(
			UpdateCacheDir() + u"/rollback.ps1"_q);
		const auto rollbackCmdStage = QDir::cleanPath(
			UpdateCacheDir() + u"/rollback.cmd"_q);

		auto script = applyPs1Body;
		script.replace(u"__APP_DIR__"_q, PsQuote(appDir));
		script.replace(u"__STAGING_DIR__"_q, PsQuote(stagingDir));
		script.replace(u"__STAGING_ROOT__"_q, PsQuote(stagingRoot));
		script.replace(u"__BACKUP_DIR__"_q, PsQuote(backupDir));
		script.replace(u"__ZIP_PATH__"_q, PsQuote(_downloadedPath));
		script.replace(u"__OLD_VER__"_q, PsQuote(_snap.currentVersion));
		script.replace(u"__NEW_VER__"_q, PsQuote(_snap.release.version));
		script.replace(u"__CREATED_AT__"_q, PsQuote(createdAt));
		script.replace(u"__ROLLBACK_PS1_STAGE__"_q, PsQuote(rollbackPs1Stage));
		script.replace(u"__ROLLBACK_CMD_STAGE__"_q, PsQuote(rollbackCmdStage));

		if (!WriteUtf8File(rollbackPs1Stage, rollbackPs1Body, true, false)
			|| !WriteUtf8File(rollbackCmdStage, rollbackCmdBody, false, false)
			|| !WriteUtf8File(applyPs1, script, true, false)) {
			failWith(u"Не удалось записать скрипты установки обновления."_q);
			return;
		}

		_snap.state = State::ReadyToRestart;
		_snap.statusMessage = u"Готово! Перезапускаем xogram с сохранением бэкапа…"_q;
		notify();

		const auto launched = QProcess::startDetached(
			u"powershell.exe"_q,
			{
				u"-NoProfile"_q,
				u"-ExecutionPolicy"_q, u"Bypass"_q,
				u"-WindowStyle"_q, u"Hidden"_q,
				u"-File"_q, applyPs1,
				u"-WaitPid"_q, QString::number(QCoreApplication::applicationPid()),
			},
			QDir::tempPath());
		if (!launched) {
			failWith(u"Не удалось запустить установщик обновления PowerShell."_q);
			return;
		}
		QTimer::singleShot(250, [] { Core::Quit(); });
	}

	void applyLinuxAppImage() {
		const auto targetAppImage = CurrentAppImagePath();
		if (targetAppImage.isEmpty()) {
			failWith(u"Не удалось определить путь текущего AppImage."_q);
			return;
		}
		QFile f(_downloadedPath);
		(void)f.setPermissions(
			f.permissions()
			| QFileDevice::ExeOwner
			| QFileDevice::ExeGroup
			| QFileDevice::ExeOther);

		const auto backupDir = BackupDirForKind(InstallKind::LinuxAppImage);
		const auto createdAt = QDateTime::currentDateTime()
			.toString(u"dd.MM.yyyy HH:mm"_q);
		const auto curSize = QFileInfo(targetAppImage).size();

		QJsonObject meta;
		meta[u"version"_q] = _snap.currentVersion;
		meta[u"replacedBy"_q] = _snap.release.version;
		meta[u"createdAt"_q] = createdAt;
		meta[u"targetPath"_q] = targetAppImage;
		meta[u"sizeBytes"_q] = static_cast<double>(curSize);
		const auto metaJson = QString::fromUtf8(
			QJsonDocument(meta).toJson(QJsonDocument::Indented));

		const auto rollbackSh = uR"SH(#!/usr/bin/env bash
set -euo pipefail
WAIT_PID="${1:-0}"
BACKUP_DIR="$(cd "$(dirname "$0")" && pwd)"
TARGET=__TARGET__
BACKUP_FILE="$BACKUP_DIR/xogram-backup.AppImage"

if [[ "$WAIT_PID" -gt 0 ]] 2>/dev/null; then
  for _ in $(seq 1 40); do
    kill -0 "$WAIT_PID" 2>/dev/null || break
    sleep 0.25
  done
fi
sleep 0.2

if [[ ! -f "$BACKUP_FILE" ]]; then
  echo "Backup AppImage not found: $BACKUP_FILE" >&2
  exit 1
fi
mv -f "$BACKUP_FILE" "$TARGET"
chmod +x "$TARGET"
rm -rf "$BACKUP_DIR"
nohup "$TARGET" >/dev/null 2>&1 &
)SH"_q;

		auto rollbackResolved = rollbackSh;
		rollbackResolved.replace(u"__TARGET__"_q, ShQuote(targetAppImage));

		const auto applySh = uR"SH(#!/usr/bin/env bash
set -euo pipefail
WAIT_PID="${1:-0}"
TARGET=__TARGET__
NEW_FILE=__NEW_FILE__
BACKUP_DIR=__BACKUP_DIR__
META_SRC=__META_SRC__
ROLLBACK_SRC=__ROLLBACK_SRC__

if [[ "$WAIT_PID" -gt 0 ]] 2>/dev/null; then
  for _ in $(seq 1 40); do
    kill -0 "$WAIT_PID" 2>/dev/null || break
    sleep 0.25
  done
fi
sleep 0.2

rm -rf "$BACKUP_DIR"
mkdir -p "$BACKUP_DIR"
cp -f "$TARGET" "$BACKUP_DIR/xogram-backup.AppImage"
chmod +x "$BACKUP_DIR/xogram-backup.AppImage"
cp -f "$META_SRC" "$BACKUP_DIR/meta.json"
cp -f "$ROLLBACK_SRC" "$BACKUP_DIR/rollback.sh"
chmod +x "$BACKUP_DIR/rollback.sh"

if ! mv -f "$NEW_FILE" "$TARGET"; then
  cp -f "$BACKUP_DIR/xogram-backup.AppImage" "$TARGET" || true
  chmod +x "$TARGET" || true
  nohup "$TARGET" >/dev/null 2>&1 &
  exit 1
fi
chmod +x "$TARGET"
nohup "$TARGET" >/dev/null 2>&1 &
rm -f "$0"
)SH"_q;

		const auto cacheDir = UpdateCacheDir();
		const auto metaStage = cacheDir + u"/meta.json"_q;
		const auto rollbackStage = cacheDir + u"/rollback.sh"_q;
		const auto applyPath = cacheDir + u"/apply_update.sh"_q;

		auto applyResolved = applySh;
		applyResolved.replace(u"__TARGET__"_q, ShQuote(targetAppImage));
		applyResolved.replace(u"__NEW_FILE__"_q, ShQuote(_downloadedPath));
		applyResolved.replace(u"__BACKUP_DIR__"_q, ShQuote(backupDir));
		applyResolved.replace(u"__META_SRC__"_q, ShQuote(metaStage));
		applyResolved.replace(u"__ROLLBACK_SRC__"_q, ShQuote(rollbackStage));

		if (!WriteUtf8File(metaStage, metaJson, false, false)
			|| !WriteUtf8File(rollbackStage, rollbackResolved, false, true)
			|| !WriteUtf8File(applyPath, applyResolved, false, true)) {
			failWith(u"Не удалось записать скрипт обновления AppImage."_q);
			return;
		}

		_snap.state = State::ReadyToRestart;
		_snap.statusMessage = u"Готово! Перезапускаем xogram с сохранением бэкапа…"_q;
		notify();

		const auto launched = QProcess::startDetached(
			u"/bin/bash"_q,
			{ applyPath, QString::number(QCoreApplication::applicationPid()) },
			QDir::tempPath());
		if (!launched) {
			failWith(u"Не удалось запустить скрипт обновления AppImage."_q);
			return;
		}
		QTimer::singleShot(250, [] { Core::Quit(); });
	}

	void prepareLinuxLocalInstall() {
		QFile f(_downloadedPath);
		(void)f.setPermissions(
			f.permissions()
			| QFileDevice::ExeOwner
			| QFileDevice::ExeGroup
			| QFileDevice::ExeOther);

		const auto stagingParent = UpdateCacheDir() + u"/extract_stage"_q;
		QDir(stagingParent).removeRecursively();
		if (!QDir().mkpath(stagingParent)) {
			failWith(u"Не удалось создать папку распаковки: %1"_q
				.arg(stagingParent));
			return;
		}

		_extractProc = new QProcess(this);
		_extractProc->setWorkingDirectory(stagingParent);
		_extractProc->setProgram(_downloadedPath);
		_extractProc->setArguments({ u"--appimage-extract"_q });
		connect(
			_extractProc,
			&QProcess::finished,
			this,
			[this, stagingParent](int exitCode, QProcess::ExitStatus exitStatus) {
				const auto stderrText = _extractProc
					? QString::fromUtf8(_extractProc->readAllStandardError()).trimmed()
					: QString();
				if (_extractProc) {
					_extractProc->deleteLater();
					_extractProc = nullptr;
				}
				const auto extracted = stagingParent + u"/squashfs-root"_q;
				if (exitStatus != QProcess::NormalExit
					|| exitCode != 0
					|| !QDir(extracted).exists()) {
					QDir(stagingParent).removeRecursively();
					failWith(u"Не удалось распаковать AppImage (код %1): %2"_q
						.arg(exitCode)
						.arg(stderrText.left(300)));
					return;
				}
				launchLinuxLocalApplyScript(stagingParent, extracted);
			});
		_extractProc->start();
	}

	void launchLinuxLocalApplyScript(
			const QString &stagingParent,
			const QString &extractedDir) {
		const auto installDir = LocalInstallRoot();
		const auto backupDir = LocalInstallBackupRoot();
		const auto launcher = LocalInstallLauncher();
		const auto createdAt = QDateTime::currentDateTime()
			.toString(u"dd.MM.yyyy HH:mm"_q);
		const auto curSize = ComputeDirectorySize(installDir);

		QJsonObject meta;
		meta[u"version"_q] = _snap.currentVersion;
		meta[u"replacedBy"_q] = _snap.release.version;
		meta[u"createdAt"_q] = createdAt;
		meta[u"targetPath"_q] = installDir;
		meta[u"sizeBytes"_q] = static_cast<double>(curSize);
		const auto metaJson = QString::fromUtf8(
			QJsonDocument(meta).toJson(QJsonDocument::Indented));

		const auto rollbackSh = uR"SH(#!/usr/bin/env bash
set -euo pipefail
WAIT_PID="${1:-0}"
BACKUP_DIR="$(cd "$(dirname "$0")" && pwd)"
INSTALL_DIR=__INSTALL_DIR__
LAUNCHER=__LAUNCHER__

if [[ "$WAIT_PID" -gt 0 ]] 2>/dev/null; then
  for _ in $(seq 1 40); do
    kill -0 "$WAIT_PID" 2>/dev/null || break
    sleep 0.25
  done
fi
sleep 0.2

rm -rf "${INSTALL_DIR}.failed"
if [[ -d "$INSTALL_DIR" ]]; then
  mv "$INSTALL_DIR" "${INSTALL_DIR}.failed"
fi
mv "$BACKUP_DIR" "$INSTALL_DIR"
rm -f "$INSTALL_DIR/meta.json" "$INSTALL_DIR/rollback.sh"
rm -rf "${INSTALL_DIR}.failed"
if [[ -x "$LAUNCHER" ]]; then
  nohup "$LAUNCHER" >/dev/null 2>&1 &
elif [[ -x "$INSTALL_DIR/AppRun" ]]; then
  nohup "$INSTALL_DIR/AppRun" >/dev/null 2>&1 &
fi
)SH"_q;

		auto rollbackResolved = rollbackSh;
		rollbackResolved.replace(u"__INSTALL_DIR__"_q, ShQuote(installDir));
		rollbackResolved.replace(u"__LAUNCHER__"_q, ShQuote(launcher));

		const auto applySh = uR"SH(#!/usr/bin/env bash
set -euo pipefail
WAIT_PID="${1:-0}"
INSTALL_DIR=__INSTALL_DIR__
BACKUP_DIR=__BACKUP_DIR__
EXTRACTED=__EXTRACTED__
STAGING_PARENT=__STAGING_PARENT__
DOWNLOADED=__DOWNLOADED__
LAUNCHER=__LAUNCHER__
META_SRC=__META_SRC__
ROLLBACK_SRC=__ROLLBACK_SRC__

if [[ "$WAIT_PID" -gt 0 ]] 2>/dev/null; then
  for _ in $(seq 1 40); do
    kill -0 "$WAIT_PID" 2>/dev/null || break
    sleep 0.25
  done
fi
sleep 0.2

rm -rf "$BACKUP_DIR"
if [[ -d "$INSTALL_DIR" ]]; then
  mv "$INSTALL_DIR" "$BACKUP_DIR"
fi
if ! mv "$EXTRACTED" "$INSTALL_DIR"; then
  if [[ -d "$BACKUP_DIR" && ! -d "$INSTALL_DIR" ]]; then
    mv "$BACKUP_DIR" "$INSTALL_DIR" || true
  fi
  exit 1
fi
cp -f "$META_SRC" "$BACKUP_DIR/meta.json"
cp -f "$ROLLBACK_SRC" "$BACKUP_DIR/rollback.sh"
chmod +x "$BACKUP_DIR/rollback.sh"
rm -rf "$STAGING_PARENT" "$DOWNLOADED"

if [[ -x "$LAUNCHER" ]]; then
  nohup "$LAUNCHER" >/dev/null 2>&1 &
elif [[ -x "$INSTALL_DIR/AppRun" ]]; then
  nohup "$INSTALL_DIR/AppRun" >/dev/null 2>&1 &
fi
rm -f "$0"
)SH"_q;

		const auto cacheDir = UpdateCacheDir();
		const auto metaStage = cacheDir + u"/meta.json"_q;
		const auto rollbackStage = cacheDir + u"/rollback.sh"_q;
		const auto applyPath = cacheDir + u"/apply_update.sh"_q;

		auto applyResolved = applySh;
		applyResolved.replace(u"__INSTALL_DIR__"_q, ShQuote(installDir));
		applyResolved.replace(u"__BACKUP_DIR__"_q, ShQuote(backupDir));
		applyResolved.replace(u"__EXTRACTED__"_q, ShQuote(extractedDir));
		applyResolved.replace(u"__STAGING_PARENT__"_q, ShQuote(stagingParent));
		applyResolved.replace(u"__DOWNLOADED__"_q, ShQuote(_downloadedPath));
		applyResolved.replace(u"__LAUNCHER__"_q, ShQuote(launcher));
		applyResolved.replace(u"__META_SRC__"_q, ShQuote(metaStage));
		applyResolved.replace(u"__ROLLBACK_SRC__"_q, ShQuote(rollbackStage));

		if (!WriteUtf8File(metaStage, metaJson, false, false)
			|| !WriteUtf8File(rollbackStage, rollbackResolved, false, true)
			|| !WriteUtf8File(applyPath, applyResolved, false, true)) {
			failWith(u"Не удалось записать скрипт локального обновления."_q);
			return;
		}

		_snap.state = State::ReadyToRestart;
		_snap.statusMessage = u"Готово! Перезапускаем xogram с сохранением бэкапа…"_q;
		notify();

		const auto launched = QProcess::startDetached(
			u"/bin/bash"_q,
			{ applyPath, QString::number(QCoreApplication::applicationPid()) },
			QDir::tempPath());
		if (!launched) {
			failWith(u"Не удалось запустить скрипт локального обновления."_q);
			return;
		}
		QTimer::singleShot(250, [] { Core::Quit(); });
	}

	Snapshot _snap;
	rpl::event_stream<> _changes;
	QNetworkAccessManager *_net = nullptr;
	QTimer *_periodicTimer = nullptr;
	QPointer<QNetworkReply> _checkReply;
	QPointer<QNetworkReply> _sumsReply;
	QPointer<QNetworkReply> _downloadReply;
	QPointer<QProcess> _extractProc;
	std::unique_ptr<QFile> _downloadFile;
	std::unique_ptr<QCryptographicHash> _hasher;
	QString _expectedSha256;
	QString _downloadedPath;
	qint64 _lastProgressNotifyMs = 0;
	bool _started = false;
	bool _userInitiatedCheck = false;
};

std::unique_ptr<Engine> &EnginePtr() {
	static std::unique_ptr<Engine> instance;
	return instance;
}

Engine &EnsureEngine() {
	auto &ptr = EnginePtr();
	if (!ptr) {
		ptr = std::make_unique<Engine>();
	}
	return *ptr;
}

} // namespace

bool Snapshot::shouldShowBanner() const {
	if (state == State::Downloading
		|| state == State::Verifying
		|| state == State::Preparing
		|| state == State::ReadyToRestart) {
		return true;
	}
	if (state == State::Available && !release.version.isEmpty()) {
		if (!skippedVersion.isEmpty()
			&& CompareVersions(skippedVersion, release.version) >= 0) {
			return false;
		}
		return true;
	}
	return false;
}

QString Snapshot::bannerText() const {
	switch (state) {
	case State::Available:
		return u"Обновить xogram (v%1)"_q.arg(release.version);
	case State::Downloading: {
		if (totalBytes > 0) {
			const auto pct = std::clamp(
				int((downloadedBytes * 100) / totalBytes),
				0,
				100);
			return u"Загрузка v%1 · %2%"_q.arg(release.version).arg(pct);
		}
		return u"Загрузка v%1…"_q.arg(release.version);
	}
	case State::Verifying:
		return u"Проверка SHA256 (v%1)…"_q.arg(release.version);
	case State::Preparing:
		return u"Подготовка и бэкап v%1…"_q.arg(release.version);
	case State::ReadyToRestart:
		return u"Перезапуск xogram…"_q;
	case State::Idle:
	case State::Checking:
	case State::UpToDate:
	case State::Error:
		return QString();
	}
	return QString();
}

bool Snapshot::supportsInAppUpdate() const {
	return (kind == InstallKind::WindowsPortable
		|| kind == InstallKind::LinuxAppImage
		|| kind == InstallKind::LinuxLocalInstall);
}

QString CurrentVersion() {
#ifdef XOGRAM_RELEASE_VERSION
	const auto custom = NormalizeVersion(
		QString::fromLatin1(XOGRAM_RELEASE_VERSION));
	if (!custom.isEmpty()) {
		return custom;
	}
#endif
	return NormalizeVersion(QString::fromLatin1(AppVersionStr));
}

int CompareVersions(const QString &a, const QString &b) {
	const auto pa = ParseVersionParts(a);
	const auto pb = ParseVersionParts(b);
	const auto count = std::max(pa.size(), pb.size());
	for (size_t i = 0; i < count; ++i) {
		const auto va = (i < pa.size()) ? pa[i] : 0;
		const auto vb = (i < pb.size()) ? pb[i] : 0;
		if (va < vb) return -1;
		if (va > vb) return 1;
	}
	return 0;
}

QString InstallKindLabel(InstallKind kind) {
	switch (kind) {
	case InstallKind::WindowsPortable:
		return u"Windows Portable (автообновление + бэкап)"_q;
	case InstallKind::LinuxAppImage:
		return u"Linux AppImage (автообновление + бэкап)"_q;
	case InstallKind::LinuxLocalInstall:
		return u"Linux Local (~/.local, автообновление + бэкап)"_q;
	case InstallKind::LinuxSystemPackage:
		return u"Системный пакет Linux (AUR / pacman)"_q;
	case InstallKind::ManualDownload:
		return u"Ручное обновление (нет прав записи в папку)"_q;
	}
	return u"Неизвестно"_q;
}

void Start() {
	EnsureEngine().start();
}

void Shutdown() {
	EnginePtr().reset();
}

Snapshot Current() {
	return EnsureEngine().snapshot();
}

rpl::producer<> Changes() {
	return EnsureEngine().changes();
}

void CheckNow(bool userInitiated) {
	EnsureEngine().checkNow(userInitiated);
}

void StartDownloadAndInstall() {
	EnsureEngine().startDownloadAndInstall();
}

void CancelDownload() {
	EnsureEngine().cancelDownload();
}

void SkipCurrentUpdate() {
	EnsureEngine().skipCurrentUpdate();
}

void ClearSkippedVersion() {
	EnsureEngine().clearSkippedVersion();
}

void SetAutoCheck(bool enabled) {
	EnsureEngine().setAutoCheck(enabled);
}

void SetIncludePreRelease(bool enabled) {
	EnsureEngine().setIncludePreRelease(enabled);
}

BackupInfo InspectBackup() {
	return EnsureEngine().inspectBackupInternal();
}

bool TriggerRollback(QString *errorOut) {
	return EnsureEngine().triggerRollback(errorOut);
}

bool RemoveBackup(QString *errorOut) {
	return EnsureEngine().removeBackup(errorOut);
}

void ShowBox(std::shared_ptr<Ui::Show> show) {
	if (!show) {
		return;
	}
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Обновления и откат xogram"_q));
		box->setWidth(st::boxWideWidth);

		const auto content = box->verticalLayout();

		const auto headerLabel = content->add(
			object_ptr<Ui::FlatLabel>(content, QString(), st::boxLabel),
			st::boxRowPadding);

		const auto statusLabel = content->add(
			object_ptr<Ui::FlatLabel>(content, QString(), st::boxDividerLabel),
			QMargins(
				st::boxRowPadding.left(),
				6,
				st::boxRowPadding.right(),
				8));

		const auto progressBar = content->add(
			object_ptr<ProgressBarWidget>(content),
			QMargins(
				st::boxRowPadding.left(),
				2,
				st::boxRowPadding.right(),
				8));

		const auto notesTitle = Ui::AddSubsectionTitle(
			content,
			rpl::single(u"Что нового"_q));
		const auto notesLabel = content->add(
			object_ptr<Ui::FlatLabel>(content, QString(), st::boxLabel),
			st::boxRowPadding);
		notesLabel->setSelectable(true);

		const auto actionRow = content->add(
			object_ptr<Ui::VerticalLayout>(content),
			QMargins(0, 8, 0, 4));

		const auto primaryBtn = actionRow->add(
			object_ptr<Ui::RoundButton>(
				actionRow,
				rpl::single(u"Проверить обновления"_q),
				st::defaultActiveButton),
			QMargins(
				st::boxRowPadding.left(),
				4,
				st::boxRowPadding.right(),
				4));
		primaryBtn->setTextTransform(
			Ui::RoundButtonTextTransform::NoTransform);

		const auto secondaryBtn = actionRow->add(
			object_ptr<Ui::RoundButton>(
				actionRow,
				rpl::single(u"Открыть на GitHub"_q),
				st::defaultLightButton),
			QMargins(
				st::boxRowPadding.left(),
				2,
				st::boxRowPadding.right(),
				4));
		secondaryBtn->setTextTransform(
			Ui::RoundButtonTextTransform::NoTransform);

		Ui::AddSkip(content);
		Ui::AddDivider(content);
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(
			content,
			rpl::single(u"Бэкап и откат версии"_q));
		const auto backupLabel = content->add(
			object_ptr<Ui::FlatLabel>(content, QString(), st::boxLabel),
			st::boxRowPadding);
		backupLabel->setSelectable(true);

		const auto rollbackBtn = content->add(
			object_ptr<Ui::RoundButton>(
				content,
				rpl::single(u"Откатиться на предыдущую версию"_q),
				st::defaultActiveButton),
			QMargins(
				st::boxRowPadding.left(),
				8,
				st::boxRowPadding.right(),
				4));
		rollbackBtn->setTextTransform(
			Ui::RoundButtonTextTransform::NoTransform);

		const auto deleteBackupBtn = content->add(
			object_ptr<Ui::RoundButton>(
				content,
				rpl::single(u"Удалить бэкап"_q),
				st::defaultLightButton),
			QMargins(
				st::boxRowPadding.left(),
				2,
				st::boxRowPadding.right(),
				6));
		deleteBackupBtn->setTextTransform(
			Ui::RoundButtonTextTransform::NoTransform);

		Ui::AddSkip(content);
		Ui::AddDivider(content);
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(
			content,
			rpl::single(u"Настройки проверки"_q));
		const auto autoCheckBox = content->add(
			object_ptr<Ui::Checkbox>(
				content,
				u"Автоматически проверять обновления (GitHub)"_q,
				Current().autoCheck,
				st::defaultBoxCheckbox),
			QMargins(
				st::boxRowPadding.left(),
				6,
				st::boxRowPadding.right(),
				4));
		autoCheckBox->checkedChanges(
		) | rpl::on_next([](bool checked) {
			SetAutoCheck(checked);
		}, autoCheckBox->lifetime());

		const auto preReleaseBox = content->add(
			object_ptr<Ui::Checkbox>(
				content,
				u"Включать тестовые сборки (pre-release)"_q,
				Current().includePreRelease,
				st::defaultBoxCheckbox),
			QMargins(
				st::boxRowPadding.left(),
				4,
				st::boxRowPadding.right(),
				8));
		preReleaseBox->checkedChanges(
		) | rpl::on_next([](bool checked) {
			SetIncludePreRelease(checked);
		}, preReleaseBox->lifetime());

		Ui::AddDividerText(
			content,
			rpl::single(
				u"Перед каждым обновлением текущая версия xogram автоматически "
				"сохраняется в бэкап. Сессия (tdata), плагины, музыка и заметки "
				"никогда не перезаписываются. Если новая сборка не запустится, "
				"можно откатиться вручную через rollback.cmd / rollback.sh в папке бэкапа."_q));

		const auto weakBox = QPointer<Ui::GenericBox>(box.get());

		const auto refresh = [=] {
			const auto snap = Current();
			headerLabel->setText(
				u"Текущая версия: v%1\nРежим: %2\nПоследняя проверка: %3"_q
					.arg(snap.currentVersion)
					.arg(InstallKindLabel(snap.kind))
					.arg(FormatDateTime(snap.lastCheckEpoch)));

			QString statusLine;
			if (!snap.errorMessage.isEmpty()) {
				statusLine = u"Ошибка: %1"_q.arg(snap.errorMessage);
			} else if (snap.state == State::Downloading) {
				const auto pct = (snap.totalBytes > 0)
					? int((snap.downloadedBytes * 100) / snap.totalBytes)
					: 0;
				statusLine = u"Скачиваем v%1: %2 / %3 (%4%)"_q
					.arg(snap.release.version)
					.arg(FormatBytes(snap.downloadedBytes))
					.arg(FormatBytes(snap.totalBytes))
					.arg(pct);
			} else if (!snap.statusMessage.isEmpty()) {
				statusLine = snap.statusMessage;
			} else {
				statusLine = u"Нажмите «Проверить обновления», чтобы свериться с GitHub."_q;
			}
			statusLabel->setText(statusLine);

			const auto showProgress = (snap.state == State::Downloading
				|| snap.state == State::Verifying
				|| snap.state == State::Preparing);
			progressBar->setVisible(showProgress);
			if (snap.state == State::Downloading && snap.totalBytes > 0) {
				progressBar->setProgress(
					double(snap.downloadedBytes) / double(snap.totalBytes));
			} else if (snap.state == State::Verifying
				|| snap.state == State::Preparing) {
				progressBar->setProgress(1.0);
			} else {
				progressBar->setProgress(0.0);
			}

			const auto hasNew = !snap.release.version.isEmpty()
				&& CompareVersions(snap.release.version, snap.currentVersion) > 0;
			notesTitle->setVisible(hasNew);
			notesLabel->setVisible(hasNew);
			if (hasNew) {
				auto summary = u"xogram v%1"_q.arg(snap.release.version);
				if (snap.release.assetSize > 0) {
					summary += u"  ·  %1"_q.arg(FormatBytes(snap.release.assetSize));
				}
				if (snap.release.preRelease) {
					summary += u"  ·  pre-release"_q;
				}
				if (!snap.release.notes.isEmpty()) {
					auto trimmed = snap.release.notes;
					if (trimmed.size() > 1200) {
						trimmed = trimmed.left(1200) + u"\n…"_q;
					}
					summary += u"\n\n"_q + trimmed;
				}
				notesLabel->setText(summary);
			}

			if (snap.state == State::Downloading) {
				primaryBtn->setText(rpl::single(u"Отменить загрузку"_q));
				primaryBtn->setClickedCallback([] { CancelDownload(); });
				secondaryBtn->setVisible(false);
			} else if (snap.state == State::Checking
				|| snap.state == State::Verifying
				|| snap.state == State::Preparing
				|| snap.state == State::ReadyToRestart) {
				primaryBtn->setText(rpl::single(u"Выполняется…"_q));
				primaryBtn->setClickedCallback([] {});
				secondaryBtn->setVisible(false);
			} else if (hasNew && snap.supportsInAppUpdate()
				&& !snap.release.assetUrl.isEmpty()) {
				primaryBtn->setText(rpl::single(
					u"Скачать и обновить до v%1 (с бэкапом)"_q
						.arg(snap.release.version)));
				primaryBtn->setClickedCallback([] { StartDownloadAndInstall(); });
				secondaryBtn->setVisible(true);
				secondaryBtn->setText(rpl::single(u"Пропустить v%1"_q
					.arg(snap.release.version)));
				secondaryBtn->setClickedCallback([=] {
					SkipCurrentUpdate();
					if (const auto b = weakBox.data()) {
						b->showToast(u"Версия v%1 скрыта до следующего релиза."_q
							.arg(snap.release.version));
					}
				});
			} else if (hasNew && snap.kind == InstallKind::LinuxSystemPackage) {
				primaryBtn->setText(rpl::single(
					u"Скопировать команду (yay -S xogram-bin)"_q));
				primaryBtn->setClickedCallback([=] {
					QGuiApplication::clipboard()->setText(u"yay -S xogram-bin"_q);
					if (const auto b = weakBox.data()) {
						b->showToast(u"Команда скопирована в буфер обмена."_q);
					}
				});
				secondaryBtn->setVisible(true);
				secondaryBtn->setText(rpl::single(
					!snap.release.aurPkgUrl.isEmpty()
						? u"Скачать .pkg.tar.zst"_q
						: u"Открыть релиз на GitHub"_q));
				secondaryBtn->setClickedCallback([=] {
					const auto target = !snap.release.aurPkgUrl.isEmpty()
						? snap.release.aurPkgUrl
						: snap.release.htmlUrl;
					QDesktopServices::openUrl(QUrl(target));
				});
			} else if (hasNew) {
				primaryBtn->setText(rpl::single(u"Открыть релиз на GitHub"_q));
				primaryBtn->setClickedCallback([=] {
					QDesktopServices::openUrl(QUrl(snap.release.htmlUrl));
				});
				secondaryBtn->setVisible(true);
				secondaryBtn->setText(rpl::single(u"Проверить снова"_q));
				secondaryBtn->setClickedCallback([] { CheckNow(true); });
			} else {
				primaryBtn->setText(rpl::single(u"Проверить обновления сейчас"_q));
				primaryBtn->setClickedCallback([] {
					ClearSkippedVersion();
					CheckNow(true);
				});
				secondaryBtn->setVisible(true);
				secondaryBtn->setText(rpl::single(u"Страница релизов GitHub"_q));
				secondaryBtn->setClickedCallback([] {
					QDesktopServices::openUrl(QUrl(
						u"https://github.com/%1/releases"_q
							.arg(QString::fromLatin1(kRepoSlug))));
				});
			}

			const auto bak = InspectBackup();
			if (bak.exists) {
				backupLabel->setText(
					u"Сохранён бэкап: v%1 (создан %2, %3)\n"
					"Аварийный откат вручную: %4"_q
						.arg(bak.version.isEmpty() ? u"предыдущая"_q : bak.version)
						.arg(bak.createdAt.isEmpty() ? u"—"_q : bak.createdAt)
						.arg(FormatBytes(bak.sizeBytes))
						.arg(bak.rollbackScript));
				rollbackBtn->setVisible(true);
				rollbackBtn->setText(rpl::single(
					u"Откатиться на v%1 и перезапустить"_q
						.arg(bak.version.isEmpty() ? u"предыдущую"_q : bak.version)));
				rollbackBtn->setClickedCallback([=] {
					show->showBox(Ui::MakeConfirmBox({
						.text = u"Откатить xogram обратно на версию v%1?\n\n"
							"Клиент закроется, вернёт файлы из бэкапа и запустится заново. "
							"Ваши чаты, сессия и настройки не затронутся."_q
								.arg(bak.version.isEmpty() ? u"предыдущую"_q : bak.version),
						.confirmed = [=](Fn<void()> closeConfirm) {
							closeConfirm();
							QString err;
							if (!TriggerRollback(&err)) {
								show->showToast(err.isEmpty()
									? u"Не удалось запустить откат."_q
									: err);
							}
						},
						.confirmText = u"Откатиться"_q,
					}));
				});
				deleteBackupBtn->setVisible(true);
				deleteBackupBtn->setText(rpl::single(
					u"Удалить бэкап (освободить %1)"_q
						.arg(FormatBytes(bak.sizeBytes))));
				deleteBackupBtn->setClickedCallback([=] {
					QString err;
					if (RemoveBackup(&err)) {
						if (const auto b = weakBox.data()) {
							b->showToast(u"Бэкап удалён."_q);
						}
					} else if (const auto b = weakBox.data()) {
						b->showToast(err);
					}
				});
			} else {
				backupLabel->setText(
					u"Бэкапов пока нет — он создастся автоматически перед первым обновлением."_q);
				rollbackBtn->setVisible(false);
				deleteBackupBtn->setVisible(false);
			}

			content->resizeToWidth(st::boxWideWidth);
		};

		refresh();
		Changes() | rpl::on_next([=] { refresh(); }, box->lifetime());

		box->addButton(rpl::single(u"Закрыть"_q), [=] { box->closeBox(); });
	}));
}

} // namespace Xogram::Updater
