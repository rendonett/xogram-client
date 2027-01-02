// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/community/xogram_community.h"

#include "base/call_delayed.h"
#include "core/application.h"
#include "data/data_peer.h"
#include "data/data_user.h"
#include "settings.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QUrl>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainterPath>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <unordered_map>

namespace Xogram::Community {
namespace {

constexpr auto kDefaultRegistryUrl = "https://raw.githubusercontent.com/rendonett/xogram/main/community/badges.json";
constexpr auto kRegistryTtlSecs = qint64(6 * 3600);

[[nodiscard]] QString StoragePath() {
	return cWorkingDir() + u"xogram/community.json"_q;
}

[[nodiscard]] int64 BarePeerId(not_null<PeerData*> peer) {
	return int64(peer->id.value & PeerId::kChatTypeMask);
}

struct State {
	Options options;
	std::unordered_map<int64, PeerInfo> localPeers;
	std::unordered_map<int64, PeerInfo> registryPeers;
	qint64 lastRegistryFetchUtc = 0;
	bool loaded = false;
	bool fetching = false;
	QNetworkAccessManager *net = nullptr;
};

[[nodiscard]] State &S() {
	static auto state = State();
	return state;
}

[[nodiscard]] rpl::event_stream<> &ChangeStream() {
	static auto stream = rpl::event_stream<>();
	return stream;
}

[[nodiscard]] QString NormalizeRole(const QString &raw) {
	const auto r = raw.trimmed().toLower();
	if (r == u"founder"_q || r == u"dev"_q || r == u"friend"_q || r == u"xogram"_q) {
		return r;
	}
	return u"xogram"_q;
}

[[nodiscard]] QString DefaultLabelForRole(const QString &role) {
	if (role == u"founder"_q) return u"Основатель xogram"_q;
	if (role == u"dev"_q) return u"Разработчик xogram"_q;
	if (role == u"friend"_q) return u"Друг в xogram"_q;
	return u"Участник xogram"_q;
}

void Save() {
	const auto &s = S();
	(void)QDir().mkpath(cWorkingDir() + u"xogram"_q);

	QJsonObject root;
	root[u"schema_version"_q] = 1;
	root[u"show_self_badge"_q] = s.options.showSelfBadge;
	root[u"self_role"_q] = s.options.selfRole;
	root[u"self_label"_q] = s.options.selfLabel;
	root[u"registry_url"_q] = s.options.registryUrl;
	root[u"auto_fetch_registry"_q] = s.options.autoFetchRegistry;
	root[u"last_registry_fetch_utc"_q] = s.lastRegistryFetchUtc;

	auto serializeMap = [](const std::unordered_map<int64, PeerInfo> &map) {
		QJsonArray arr;
		for (const auto &[id, info] : map) {
			if (id <= 0) continue;
			QJsonObject o;
			o[u"id"_q] = qint64(id);
			o[u"role"_q] = info.role;
			o[u"label"_q] = info.label;
			o[u"source"_q] = info.source;
			o[u"gifts_count"_q] = info.giftsCount;
			o[u"updated_at"_q] = info.updatedAt;
			arr.push_back(o);
		}
		return arr;
	};

	root[u"peers"_q] = serializeMap(s.localPeers);
	root[u"registry_cache"_q] = serializeMap(s.registryPeers);

	QSaveFile sf(StoragePath());
	if (sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		const auto data = QJsonDocument(root).toJson(QJsonDocument::Indented);
		if (sf.write(data) == data.size()) {
			(void)sf.commit();
		}
	}
}

void Load() {
	auto &s = S();
	if (s.loaded) return;
	s.loaded = true;

	QFile f(StoragePath());
	if (!f.open(QIODevice::ReadOnly)) return;
	const auto doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isObject()) return;
	const auto root = doc.object();

	if (root.contains(u"show_self_badge"_q)) {
		s.options.showSelfBadge = root.value(u"show_self_badge"_q).toBool(true);
	}
	if (root.contains(u"self_role"_q)) {
		s.options.selfRole = NormalizeRole(root.value(u"self_role"_q).toString());
	}
	if (root.contains(u"self_label"_q)) {
		const auto lbl = root.value(u"self_label"_q).toString().trimmed();
		if (!lbl.isEmpty()) s.options.selfLabel = lbl;
	}
	if (root.contains(u"registry_url"_q)) {
		const auto u = root.value(u"registry_url"_q).toString().trimmed();
		if (!u.isEmpty()) s.options.registryUrl = u;
	}
	if (root.contains(u"auto_fetch_registry"_q)) {
		s.options.autoFetchRegistry = root.value(u"auto_fetch_registry"_q).toBool(true);
	}
	s.lastRegistryFetchUtc = root.value(u"last_registry_fetch_utc"_q).toVariant().toLongLong();

	auto loadArr = [](const QJsonArray &arr, std::unordered_map<int64, PeerInfo> &dst, const QString &defaultSource) {
		for (const auto &val : arr) {
			if (!val.isObject()) continue;
			const auto o = val.toObject();
			const int64 id = o.value(u"id"_q).toVariant().toLongLong();
			if (id <= 0) continue;
			PeerInfo info;
			info.bareId = id;
			info.role = NormalizeRole(o.value(u"role"_q).toString());
			info.label = o.value(u"label"_q).toString().trimmed();
			if (info.label.isEmpty()) info.label = DefaultLabelForRole(info.role);
			info.source = o.value(u"source"_q).toString().trimmed();
			if (info.source.isEmpty()) info.source = defaultSource;
			info.giftsCount = std::max(0, o.value(u"gifts_count"_q).toInt(0));
			info.updatedAt = o.value(u"updated_at"_q).toVariant().toLongLong();
			dst[id] = std::move(info);
		}
	};

	loadArr(root.value(u"peers"_q).toArray(), s.localPeers, u"p2p"_q);
	loadArr(root.value(u"registry_cache"_q).toArray(), s.registryPeers, u"registry"_q);
}

[[nodiscard]] bool ParseRegistryJson(
		const QByteArray &bytes,
		std::unordered_map<int64, PeerInfo> &out) {
	const auto doc = QJsonDocument::fromJson(bytes);
	if (!doc.isObject()) return false;
	const auto root = doc.object();
	const auto now = QDateTime::currentSecsSinceEpoch();

	auto ingestList = [&](const QJsonArray &arr, const QString &defaultRole) {
		for (const auto &v : arr) {
			if (v.isDouble() || v.isString()) {
				const int64 id = v.toVariant().toLongLong();
				if (id <= 0) continue;
				PeerInfo info;
				info.bareId = id;
				info.role = NormalizeRole(defaultRole);
				info.label = DefaultLabelForRole(info.role);
				info.source = u"registry"_q;
				info.updatedAt = now;
				out[id] = std::move(info);
			} else if (v.isObject()) {
				const auto o = v.toObject();
				const int64 id = o.value(u"id"_q).toVariant().toLongLong();
				if (id <= 0) continue;
				PeerInfo info;
				info.bareId = id;
				info.role = NormalizeRole(o.value(u"role"_q).toString(defaultRole));
				info.label = o.value(u"label"_q).toString().trimmed();
				if (info.label.isEmpty()) info.label = DefaultLabelForRole(info.role);
				info.source = u"registry"_q;
				info.giftsCount = std::max(0, o.value(u"gifts_count"_q).toInt(0));
				info.updatedAt = now;
				out[id] = std::move(info);
			}
		}
	};

	ingestList(root.value(u"members"_q).toArray(), u"xogram"_q);
	ingestList(root.value(u"friends"_q).toArray(), u"friend"_q);
	ingestList(root.value(u"founders"_q).toArray(), u"founder"_q);
	ingestList(root.value(u"devs"_q).toArray(), u"dev"_q);
	ingestList(root.value(u"channels"_q).toArray(), u"founder"_q);
	return true;
}

} // namespace

void Start() {
	Load();
	const auto &s = S();
	if (!s.options.autoFetchRegistry || s.options.registryUrl.trimmed().isEmpty()) {
		return;
	}
	const auto now = QDateTime::currentSecsSinceEpoch();
	if (s.lastRegistryFetchUtc > 0 && (now - s.lastRegistryFetchUtc) < kRegistryTtlSecs) {
		return;
	}
	base::call_delayed(4500, QCoreApplication::instance(), [] {
		RefreshRegistryNow(nullptr);
	});
}

const Options &CurrentOptions() {
	Load();
	return S().options;
}

void ApplyOptions(Options options) {
	Load();
	options.selfRole = NormalizeRole(options.selfRole);
	if (options.selfLabel.trimmed().isEmpty()) {
		options.selfLabel = DefaultLabelForRole(options.selfRole);
	}
	if (options.registryUrl.trimmed().isEmpty()) {
		options.registryUrl = QString::fromLatin1(kDefaultRegistryUrl);
	}
	S().options = std::move(options);
	Save();
	ChangeStream().fire({});
}

std::optional<PeerInfo> LookupBareId(int64 bareId) {
	Load();
	if (bareId <= 0) return std::nullopt;
	const auto &s = S();
	if (const auto it = s.registryPeers.find(bareId); it != s.registryPeers.end()) {
		auto info = it->second;
		if (const auto lit = s.localPeers.find(bareId); lit != s.localPeers.end()) {
			info.giftsCount = std::max(info.giftsCount, lit->second.giftsCount);
		}
		return info;
	}
	if (const auto it = s.localPeers.find(bareId); it != s.localPeers.end()) {
		return it->second;
	}
	return std::nullopt;
}

std::optional<PeerInfo> LookupPeer(not_null<PeerData*> peer) {
	Load();
	const auto bareId = BarePeerId(peer);
	if (auto found = LookupBareId(bareId)) {
		return found;
	}
	const auto &opts = S().options;
	if (peer->isSelf() && opts.showSelfBadge) {
		return PeerInfo{
			.bareId = bareId,
			.role = opts.selfRole,
			.label = opts.selfLabel,
			.source = u"self"_q,
		};
	}
	return std::nullopt;
}

bool IsXogramPeer(not_null<PeerData*> peer) {
	return LookupPeer(peer).has_value();
}

void RegisterPeer(
		int64 bareId,
		const QString &role,
		const QString &label,
		const QString &source,
		int giftsCount) {
	Load();
	if (bareId <= 0) return;
	auto &s = S();
	PeerInfo info;
	info.bareId = bareId;
	info.role = NormalizeRole(role);
	info.label = label.trimmed().isEmpty() ? DefaultLabelForRole(info.role) : label.trimmed();
	info.source = source.trimmed().isEmpty() ? u"p2p"_q : source.trimmed();
	info.giftsCount = std::max(0, giftsCount);
	info.updatedAt = QDateTime::currentSecsSinceEpoch();

	if (const auto it = s.localPeers.find(bareId); it != s.localPeers.end()) {
		if (giftsCount <= 0) {
			info.giftsCount = it->second.giftsCount;
		}
	}
	s.localPeers[bareId] = std::move(info);
	Save();
	ChangeStream().fire({});
}

void RemovePeer(int64 bareId) {
	Load();
	auto &s = S();
	if (s.localPeers.erase(bareId) > 0) {
		Save();
		ChangeStream().fire({});
	}
}

std::vector<PeerInfo> AllKnownPeers() {
	Load();
	const auto &s = S();
	std::unordered_map<int64, PeerInfo> merged = s.localPeers;
	for (const auto &[id, info] : s.registryPeers) {
		auto entry = info;
		if (const auto it = merged.find(id); it != merged.end()) {
			entry.giftsCount = std::max(entry.giftsCount, it->second.giftsCount);
		}
		merged[id] = std::move(entry);
	}
	std::vector<PeerInfo> out;
	out.reserve(merged.size());
	for (auto &[_, info] : merged) {
		out.push_back(std::move(info));
	}
	std::sort(out.begin(), out.end(), [](const PeerInfo &a, const PeerInfo &b) {
		if (a.isFounder() != b.isFounder()) return a.isFounder();
		if (a.updatedAt != b.updatedAt) return a.updatedAt > b.updatedAt;
		return a.bareId < b.bareId;
	});
	return out;
}

int KnownPeersCount() {
	return int(AllKnownPeers().size());
}

void RefreshRegistryNow(Fn<void(bool ok, int count, QString error)> done) {
	Load();
	auto &s = S();
	const QString urlStr = s.options.registryUrl.trimmed();
	if (urlStr.isEmpty()) {
		if (done) done(false, 0, u"URL реестра не указан."_q);
		return;
	}
	if (s.fetching) {
		if (done) done(false, 0, u"Обновление уже выполняется…"_q);
		return;
	}
	if (!s.net) {
		s.net = new QNetworkAccessManager(QCoreApplication::instance());
	}
	s.fetching = true;

	QNetworkRequest req{ QUrl(urlStr) };
	req.setHeader(QNetworkRequest::UserAgentHeader, u"xogram-community/1.0"_q);
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	req.setTransferTimeout(12000);

	auto *reply = s.net->get(req);
	QObject::connect(reply, &QNetworkReply::finished, [reply, done] {
		auto &st = S();
		st.fetching = false;
		const auto err = reply->error();
		const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const auto body = reply->readAll();
		const auto errText = reply->errorString();
		reply->deleteLater();

		if (err != QNetworkReply::NoError || (status > 0 && status >= 400)) {
			if (done) {
				done(false, 0, status > 0 ? u"HTTP %1"_q.arg(status) : errText);
			}
			return;
		}
		std::unordered_map<int64, PeerInfo> parsed;
		if (!ParseRegistryJson(body, parsed)) {
			if (done) done(false, 0, u"Неверный JSON формат реестра."_q);
			return;
		}
		st.registryPeers = std::move(parsed);
		st.lastRegistryFetchUtc = QDateTime::currentSecsSinceEpoch();
		Save();
		ChangeStream().fire({});
		if (done) done(true, int(st.registryPeers.size()), QString());
	});
}

rpl::producer<> Changes() {
	return ChangeStream().events();
}

void PaintXogramBadge(QPainter &p, const QRect &rect, bool isFounder) {
	if (rect.width() <= 2 || rect.height() <= 2) return;
	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);

	const auto sz = std::min(rect.width(), rect.height());
	const QRectF r(
		rect.x() + (rect.width() - sz) * 0.5,
		rect.y() + (rect.height() - sz) * 0.5,
		sz,
		sz);
	const qreal radius = sz * 0.34;

	QLinearGradient grad(r.topLeft(), r.bottomRight());
	if (isFounder) {
		grad.setColorAt(0.0, QColor(0xF5, 0x9E, 0x0B)); // warm amber gold
		grad.setColorAt(0.5, QColor(0x8B, 0x5C, 0xF6)); // vivid violet
		grad.setColorAt(1.0, QColor(0x06, 0xB6, 0xD4)); // electric cyan
	} else {
		grad.setColorAt(0.0, QColor(0x63, 0x66, 0xF1)); // xogram indigo
		grad.setColorAt(1.0, QColor(0x06, 0xB6, 0xD4)); // xogram cyan
	}

	p.setPen(isFounder
		? QPen(QColor(0xFE, 0xF3, 0xC7, 210), std::max<qreal>(1.0, sz * 0.07))
		: QPen(QColor(255, 255, 255, 65), std::max<qreal>(0.75, sz * 0.05)));
	p.setBrush(grad);
	p.drawRoundedRect(r.adjusted(0.6, 0.6, -0.6, -0.6), radius, radius);

	// Crisp geometric white "X" mark inside the rounded badge.
	const qreal pad = sz * 0.29;
	QPen xPen(Qt::white, std::max<qreal>(1.5, sz * 0.145), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
	p.setPen(xPen);
	p.drawLine(QPointF(r.left() + pad, r.top() + pad), QPointF(r.right() - pad, r.bottom() - pad));
	p.drawLine(QPointF(r.right() - pad, r.top() + pad), QPointF(r.left() + pad, r.bottom() - pad));

	p.restore();
}

void ShowCommunityBox(std::shared_ptr<Ui::Show> show) {
	Load();
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"xogram Community & Бейджи"_q));
		box->setWidth(st::boxWideWidth);

		const auto content = box->verticalLayout();
		auto opts = CurrentOptions();

		Ui::AddDividerText(
			content,
			rpl::single(u"Уникальные бейджи возле имён пользователей xogram + взаимная видимость "
				"фейк NFT-подарков между друзьями. Друзья обнаруживаются автоматически по "
				"карточке .sharevault (#xgnft) или через общий JSON-реестр."_q));

		Ui::AddSkip(content);
		const auto selfCheck = content->add(
			object_ptr<Ui::Checkbox>(
				content,
				u"Показывать мой бейдж xogram возле имени"_q,
				opts.showSelfBadge,
				st::defaultBoxCheckbox),
			st::boxRowPadding);

		const auto autoFetchCheck = content->add(
			object_ptr<Ui::Checkbox>(
				content,
				u"Автоматически обновлять общий реестр сообщества"_q,
				opts.autoFetchRegistry,
				st::defaultBoxCheckbox),
			st::boxRowPadding);

		Ui::AddSkip(content);
		Ui::AddSubsectionTitle(content, rpl::single(u"URL реестра (GitHub / свой VPS)"_q));
		const auto urlField = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(u"https://raw.githubusercontent.com/.../badges.json"_q),
				opts.registryUrl),
			st::boxRowPadding);

		Ui::AddSkip(content);
		const auto syncBtn = content->add(
			object_ptr<Ui::SettingsButton>(
				content,
				rpl::single(u"🔄 Обновить реестр сейчас"_q),
				st::settingsButtonNoIcon));
		syncBtn->setClickedCallback([=] {
			auto cur = CurrentOptions();
			cur.registryUrl = urlField->getLastText().trimmed();
			ApplyOptions(std::move(cur));
			RefreshRegistryNow([show](bool ok, int count, QString err) {
				show->showToast(ok
					? u"Реестр xogram обновлён: %1 участников."_q.arg(count)
					: u"Не удалось обновить реестр: %1"_q.arg(err));
			});
		});

		Ui::AddSkip(content);
		Ui::AddDivider(content);
		Ui::AddSkip(content);
		Ui::AddSubsectionTitle(content, rpl::single(u"Добавить друга вручную (User ID)"_q));

		const auto peerIdField = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(u"Telegram User ID друга (например 123456789)"_q),
				QString()),
			st::boxRowPadding);

		const auto addFriendBtn = content->add(
			object_ptr<Ui::SettingsButton>(
				content,
				rpl::single(u"✦ Добавить друга в список xogram"_q),
				st::settingsButtonNoIcon));

		Ui::AddSkip(content);
		Ui::AddSubsectionTitle(content, rpl::single(u"Известные пользователи xogram"_q));
		const auto listWrap = content->add(object_ptr<Ui::VerticalLayout>(content));

		const auto rebuildList = [=] {
			while (listWrap->count() > 0) {
				delete listWrap->widgetAt(0);
			}
			const auto peers = AllKnownPeers();
			if (peers.empty()) {
				Ui::AddDividerText(
					listWrap,
					rpl::single(u"Пока нет добавленных друзей. Отправь другу .sharevault в чате "
						"или добавь его Telegram ID выше!"_q));
				return;
			}
			for (const auto &p : peers) {
				const QString title = u"ID %1 · %2%3"_q
					.arg(p.bareId)
					.arg(p.label)
					.arg(p.giftsCount > 0 ? u" · 🎁 %1 NFT"_q.arg(p.giftsCount) : QString());
				const auto row = listWrap->add(object_ptr<Ui::SettingsButton>(
					listWrap,
					rpl::single(title),
					st::settingsButtonNoIcon));
				if (p.source != u"registry"_q) {
					const int64 bid = p.bareId;
					row->setClickedCallback([=] {
						RemovePeer(bid);
						show->showToast(u"Пользователь %1 удалён из локального списка."_q.arg(bid));
					});
				}
			}
			listWrap->resizeToWidth(st::boxWideWidth);
		};

		addFriendBtn->setClickedCallback([=] {
			bool ok = false;
			const int64 uid = peerIdField->getLastText().trimmed().toLongLong(&ok);
			if (!ok || uid <= 0) {
				show->showToast(u"Введи корректный числовой Telegram User ID."_q);
				return;
			}
			RegisterPeer(uid, u"friend"_q, u"Друг в xogram"_q, u"manual"_q, 0);
			peerIdField->setText(QString());
			show->showToast(u"✦ Бейдж xogram включён для ID %1!"_q.arg(uid));
		});

		Changes() | rpl::on_next([=] {
			rebuildList();
		}, listWrap->lifetime());
		rebuildList();

		box->addButton(rpl::single(u"Сохранить"_q), [=] {
			auto updated = CurrentOptions();
			updated.showSelfBadge = selfCheck->checked();
			updated.autoFetchRegistry = autoFetchCheck->checked();
			updated.registryUrl = urlField->getLastText().trimmed();
			ApplyOptions(std::move(updated));
			box->closeBox();
			show->showToast(u"Настройки xogram Community сохранены."_q);
		});
		box->addButton(rpl::single(u"Закрыть"_q), [=] { box->closeBox(); });
	}));
}

} // namespace Xogram::Community
