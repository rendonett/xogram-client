// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/media/link_download.h"

#include "data/data_thread.h"
#include "history/history.h"
#include "history/history_item.h"
#include "mainwidget.h"
#include "settings.h"
#include "ui/layers/generic_box.h"
#include "ui/text/text_entity.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "xogram/plugins/xogram_plugins.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QProcess>
#include <QtCore/QProcessEnvironment>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>

namespace Xogram::LinkDownload {
namespace {

constexpr auto kMaxSize = "1900M"; // under the 2 GB upload limit

[[nodiscard]] QStringList Links(not_null<HistoryItem*> item) {
	auto result = QStringList();
	const auto &text = item->originalText();
	for (const auto &entity : text.entities) {
		if (entity.type() == EntityType::Url) {
			result.push_back(text.text.mid(entity.offset(), entity.length()));
		} else if (entity.type() == EntityType::CustomUrl) {
			result.push_back(entity.data());
		}
	}
	result.removeDuplicates();
	result.removeIf([](const QString &url) {
		return !url.startsWith(u"http"_q, Qt::CaseInsensitive)
			|| url.contains(u"t.me/"_q, Qt::CaseInsensitive)
			|| url.contains(u"telegram.me/"_q, Qt::CaseInsensitive);
	});
	return result;
}

[[nodiscard]] QString Short(const QString &url) {
	const auto host = QUrl(url).host();
	return host.isEmpty() ? url.left(40) : host;
}

[[nodiscard]] QString FindBundledTool(const QString &baseName) {
	QString fileName = baseName;
#ifdef Q_OS_WIN
	if (!fileName.endsWith(u".exe"_q, Qt::CaseInsensitive)) {
		fileName += u".exe"_q;
	}
#endif
	const auto exeDir = cExeDir();
	for (const auto &cand : { exeDir + u"tools/"_q + fileName, exeDir + fileName }) {
		const QFileInfo fi(cand);
		if (fi.exists() && fi.isFile() && fi.isExecutable()) {
			return fi.absoluteFilePath();
		}
	}
	return QStandardPaths::findExecutable(baseName);
}

struct Job {
	QPointer<QProcess> process;
	QString folder;
	QString file;
	bool cancelled = false;
};

void Start(
		not_null<Window::SessionController*> controller,
		not_null<Data::Thread*> thread,
		const QString &url) {
	const auto weak = base::make_weak(controller);
	const auto threadWeak = base::make_weak(thread);
	const auto job = std::make_shared<Job>();
	const auto status = std::make_shared<rpl::variable<QString>>(
		u"Getting ready…"_q);
	const auto cancel = [=] {
		if (job->cancelled) {
			return;
		}
		job->cancelled = true;
		if (job->process) {
			job->process->kill();
		}
	};
	const auto box = controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Downloading the video"_q));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(Short(url)),
			st::boxLabel));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			status->value(),
			st::boxDividerLabel));
		box->addButton(rpl::single(u"Cancel"_q), [=] {
			cancel();
			box->closeBox();
		});
		box->boxClosing() | rpl::on_next([=] {
			if (job->file.isEmpty()) {
				cancel();
			}
		}, box->lifetime());
	}));
	controller->lifetime().add([=] { cancel(); });
	const auto bundledYtDlp = FindBundledTool(u"yt-dlp"_q);
	const auto python = Plugins::CurrentPythonPaths();
	if (bundledYtDlp.isEmpty() && python.executable.isEmpty()) {
		*status = u"yt-dlp or Python is not found: needed for link downloads."_q;
		return;
	}
	if (!python.sitePackages.isEmpty()) {
		QDir().mkpath(python.sitePackages);
	}
	job->folder = cWorkingDir() + u"xogram/tmp/downloads"_q;
	QDir().mkpath(job->folder);
	auto environment = QProcessEnvironment::systemEnvironment();
	if (!python.sitePackages.isEmpty()) {
		const auto existingPyPath = environment.value(u"PYTHONPATH"_q);
		environment.insert(
			u"PYTHONPATH"_q,
			existingPyPath.isEmpty()
				? python.sitePackages
				: (python.sitePackages + QDir::listSeparator() + existingPyPath));
	}
	environment.insert(u"PYTHONIOENCODING"_q, u"utf-8"_q);

	const auto finished = [=](QString error) {
		if (job->cancelled) {
			return;
		}
		if (box) {
			box->closeBox();
		}
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		if (!error.isEmpty()) {
			strong->showToast(error);
			return;
		}
		const auto target = threadWeak.get();
		if (!target || !strong->content()->sendPaths(target, { job->file })) {
			strong->showToast(u"Downloaded: %1"_q.arg(job->file));
		}
	};
	const auto attachStartError = [=](QProcess *proc, QString what) {
		QObject::connect(
			proc,
			&QProcess::errorOccurred,
			proc,
			[=](QProcess::ProcessError err) {
				if (err == QProcess::FailedToStart) {
					proc->deleteLater();
					finished(what + u": could not start Python."_q);
				}
			});
	};
	const auto download = [=] {
		auto process = new QProcess();
		job->process = process;
		process->setProcessEnvironment(environment);
		process->setProcessChannelMode(QProcess::MergedChannels);
		const auto ffmpegPath = FindBundledTool(u"ffmpeg"_q);
		const auto merge = !ffmpegPath.isEmpty();
		auto arguments = QStringList();
		if (bundledYtDlp.isEmpty()) {
			arguments.append({ u"-m"_q, u"yt_dlp"_q });
		}
		arguments.append({
			u"--no-playlist"_q,
			u"--newline"_q,
			u"--no-colors"_q,
			u"--progress"_q,
			u"--max-filesize"_q, QString::fromLatin1(kMaxSize),
			u"-o"_q, QDir(job->folder).filePath(u"%(title).80B [%(id)s].%(ext)s"_q),
			u"--print"_q, u"after_move:XOGRAM_FILE %(filepath)s"_q,
			u"-f"_q,
			merge
				? u"bv*[height<=1080][ext=mp4]+ba[ext=m4a]/b[ext=mp4]/bv*+ba/b"_q
				: u"b[ext=mp4][vcodec!=none][acodec!=none]/b"_q,
		});
		if (merge) {
			arguments.append({ u"--merge-output-format"_q, u"mp4"_q });
			arguments.append({ u"--ffmpeg-location"_q, QFileInfo(ffmpegPath).absolutePath() });
		}
		arguments.push_back(u"--"_q);
		arguments.push_back(url);
		auto lastError = std::make_shared<QString>();
		const auto handleLine = [=](const QString &line) {
			if (line.startsWith(u"XOGRAM_FILE "_q)) {
				job->file = line.mid(12);
			} else if (line.startsWith(u"[download]"_q)) {
				static const auto percent = QRegularExpression(
					u"([0-9.]+)%"_q);
				const auto match = percent.match(line);
				if (match.hasMatch()) {
					*status = u"Downloading… %1%"_q.arg(match.captured(1));
				}
			} else if (line.startsWith(u"ERROR:"_q)) {
				*lastError = line.mid(6).trimmed();
			} else if (line.contains(u"Merger"_q)) {
				*status = u"Joining the picture and the sound…"_q;
			}
		};
		QObject::connect(process, &QProcess::readyRead, process, [=] {
			while (process->canReadLine()) {
				handleLine(QString::fromUtf8(process->readLine()).trimmed());
			}
		});
		attachStartError(process, u"Could not download the video"_q);
		QObject::connect(process, &QProcess::finished, process, [=](int code) {
			const auto rest = QString::fromUtf8(process->readAll());
			for (const auto &line : rest.split('\n')) {
				const auto trimmed = line.trimmed();
				if (!trimmed.isEmpty()) {
					handleLine(trimmed);
				}
			}
			process->deleteLater();
			if (code == 0 && !job->file.isEmpty() && QFile::exists(job->file)) {
				finished(QString());
			} else {
				finished(lastError->isEmpty()
					? u"Could not download the video."_q
					: (u"Could not download: "_q + *lastError));
			}
		});
		*status = u"Downloading…"_q;
		process->start(bundledYtDlp.isEmpty() ? python.executable : bundledYtDlp, arguments);
	};
	if (!bundledYtDlp.isEmpty()) {
		download();
		return;
	}
	// yt-dlp is set up the first time, into xogram's own packages.
	auto check = new QProcess();
	job->process = check;
	check->setProcessEnvironment(environment);
	attachStartError(check, u"Could not check yt-dlp"_q);
	QObject::connect(check, &QProcess::finished, check, [=](int code) {
		check->deleteLater();
		if (job->cancelled) {
			return;
		} else if (code == 0) {
			download();
			return;
		}
		*status = u"Setting up the downloader (yt-dlp), once…"_q;
		auto install = new QProcess();
		job->process = install;
		install->setProcessEnvironment(environment);
		attachStartError(install, u"Could not set up yt-dlp"_q);
		QObject::connect(install, &QProcess::finished, install, [=](int code) {
			install->deleteLater();
			if (job->cancelled) {
				return;
			} else if (code != 0) {
				finished(u"Could not set up yt-dlp: "_q
					+ QString::fromUtf8(install->readAllStandardError()).trimmed().right(200));
				return;
			}
			download();
		});
		install->start(python.executable, {
			u"-m"_q, u"pip"_q, u"install"_q,
			u"--disable-pip-version-check"_q, u"--quiet"_q,
			u"--upgrade"_q,
			u"--target"_q, python.sitePackages,
			u"yt-dlp"_q,
		});
	});
	check->start(python.executable, { u"-c"_q, u"import yt_dlp"_q });
}

} // namespace

void FillMessageMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<HistoryItem*> item,
		not_null<Window::SessionController*> controller) {
	const auto links = Links(item);
	if (links.isEmpty()) {
		return;
	}
	const auto thread = item->history()->threadFor(
		item->topicRootId(),
		item->sublistPeerId());
	if (!thread) {
		return;
	}
	const auto weak = base::make_weak(controller);
	const auto threadWeak = base::make_weak(thread);
	const auto start = [=](QString url) {
		const auto strong = weak.get();
		const auto target = threadWeak.get();
		if (strong && target) {
			Start(strong, target, url);
		}
	};
	if (links.size() == 1) {
		menu->addAction(u"Download the video"_q, [=] {
			start(links.front());
		}, &st::menuIconDownload);
		return;
	}
	auto submenu = std::make_unique<Ui::PopupMenu>(menu, menu->st());
	for (const auto &url : links) {
		submenu->addAction(Short(url) + u" · "_q + url.right(24), [=] {
			start(url);
		});
	}
	menu->addAction(
		u"Download the video"_q,
		std::move(submenu),
		&st::menuIconDownload);
}

} // namespace Xogram::LinkDownload
