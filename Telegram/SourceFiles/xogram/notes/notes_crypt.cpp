// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_crypt.h"

#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/fields/password_input.h"
#include "ui/widgets/labels.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

#include <openssl/evp.h>
#include <openssl/rand.h>

namespace Xogram::Notes {
namespace {

constexpr auto kIvSize = 16;
constexpr auto kSaltSize = 16;
constexpr auto kTagSize = 16;
constexpr auto kKeySize = 32;
constexpr auto kIterations = 210000;

[[nodiscard]] QByteArray Key(const QString &password, const QByteArray &salt) {
	auto utf8 = password.toUtf8();
	auto result = QByteArray(kKeySize, Qt::Uninitialized);
	const auto ok = PKCS5_PBKDF2_HMAC(
		utf8.constData(),
		utf8.size(),
		reinterpret_cast<const unsigned char*>(salt.constData()),
		salt.size(),
		kIterations,
		EVP_sha512(),
		kKeySize,
		reinterpret_cast<unsigned char*>(result.data()));
	OPENSSL_cleanse(utf8.data(), utf8.size());
	return (ok == 1) ? result : QByteArray();
}

[[nodiscard]] QByteArray Seal(
		const QByteArray &plain,
		const QByteArray &key,
		const QByteArray &iv) {
	if (key.size() != kKeySize) {
		return {};
	}
	const auto ctx = EVP_CIPHER_CTX_new();
	auto result = QByteArray(plain.size() + kTagSize, Qt::Uninitialized);
	auto ok = (ctx != nullptr);
	auto length = 0;
	auto total = 0;
	const auto out = reinterpret_cast<unsigned char*>(result.data());
	ok = ok && EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr);
	ok = ok && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, kIvSize, nullptr);
	ok = ok && EVP_EncryptInit_ex(
		ctx,
		nullptr,
		nullptr,
		reinterpret_cast<const unsigned char*>(key.constData()),
		reinterpret_cast<const unsigned char*>(iv.constData()));
	ok = ok && EVP_EncryptUpdate(
		ctx,
		out,
		&length,
		reinterpret_cast<const unsigned char*>(plain.constData()),
		plain.size());
	total = length;
	ok = ok && EVP_EncryptFinal_ex(ctx, out + total, &length);
	total += length;
	// WebCrypto's AES-GCM puts the tag after the text, so do we.
	ok = ok && EVP_CIPHER_CTX_ctrl(
		ctx,
		EVP_CTRL_GCM_GET_TAG,
		kTagSize,
		out + total);
	if (ctx) {
		EVP_CIPHER_CTX_free(ctx);
	}
	return ok ? result.left(total + kTagSize) : QByteArray();
}

[[nodiscard]] std::optional<QByteArray> Open(
		const QByteArray &sealed,
		const QByteArray &key,
		const QByteArray &iv) {
	if (sealed.size() < kTagSize) {
		return std::nullopt;
	}
	const auto size = int(sealed.size()) - kTagSize;
	const auto ctx = EVP_CIPHER_CTX_new();
	auto result = QByteArray(std::max(size, 1), Qt::Uninitialized);
	auto ok = (ctx != nullptr);
	auto length = 0;
	auto total = 0;
	const auto out = reinterpret_cast<unsigned char*>(result.data());
	ok = ok && EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr);
	ok = ok && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, kIvSize, nullptr);
	ok = ok && EVP_DecryptInit_ex(
		ctx,
		nullptr,
		nullptr,
		reinterpret_cast<const unsigned char*>(key.constData()),
		reinterpret_cast<const unsigned char*>(iv.constData()));
	ok = ok && EVP_DecryptUpdate(
		ctx,
		out,
		&length,
		reinterpret_cast<const unsigned char*>(sealed.constData()),
		size);
	total = length;
	auto tag = sealed.mid(size);
	ok = ok && EVP_CIPHER_CTX_ctrl(
		ctx,
		EVP_CTRL_GCM_SET_TAG,
		kTagSize,
		tag.data());
	ok = ok && (EVP_DecryptFinal_ex(ctx, out + total, &length) > 0);
	total += length;
	if (ctx) {
		EVP_CIPHER_CTX_free(ctx);
	}
	if (!ok) {
		return std::nullopt;
	}
	return result.left(total);
}

} // namespace

// PasswordInput is a QLineEdit, not an RpWidget: rows need a wrap.
not_null<Ui::PasswordInput*> AddPasswordField(
		not_null<Ui::GenericBox*> box,
		const QString &placeholder) {
	const auto wrap = box->addRow(object_ptr<Ui::RpWidget>(box));
	const auto field = Ui::CreateChild<Ui::PasswordInput>(
		wrap,
		st::defaultInputField,
		rpl::single(placeholder));
	wrap->resize(wrap->width(), field->height());
	wrap->widthValue() | rpl::on_next([=](int width) {
		field->resize(width, field->height());
		field->moveToLeft(0, 0);
	}, wrap->lifetime());
	return field;
}

namespace {

[[nodiscard]] QJsonObject Parse(const QByteArray &file) {
	return QJsonDocument::fromJson(file).object();
}

} // namespace

bool IsEncryptedNote(const QString &rel) {
	return rel.endsWith(QLatin1String(kEncryptedExtension), Qt::CaseInsensitive);
}

QByteArray EncryptNote(
		const QString &text,
		const QString &password,
		const QString &hint) {
	auto iv = QByteArray(kIvSize, Qt::Uninitialized);
	auto salt = QByteArray(kSaltSize, Qt::Uninitialized);
	if (RAND_bytes(reinterpret_cast<unsigned char*>(iv.data()), kIvSize) != 1
		|| RAND_bytes(
			reinterpret_cast<unsigned char*>(salt.data()),
			kSaltSize) != 1) {
		return QByteArray();
	}
	const auto sealed = Seal(text.toUtf8(), Key(password, salt), iv);
	if (sealed.isEmpty()) {
		return QByteArray();
	}
	const auto object = QJsonObject{
		{ u"version"_q, u"2.0"_q },
		{ u"hint"_q, hint },
		{ u"encodedData"_q, QString::fromLatin1((iv + salt + sealed).toBase64()) },
	};
	return QJsonDocument(object).toJson(QJsonDocument::Indented);
}

std::optional<QString> DecryptNote(
		const QByteArray &file,
		const QString &password) {
	const auto object = Parse(file);
	if (object.value(u"version"_q).toString() != u"2.0"_q) {
		return std::nullopt; // 1.0 is outdated, 3.0 not supported yet
	}
	const auto data = QByteArray::fromBase64(
		object.value(u"encodedData"_q).toString().toLatin1());
	if (data.size() < kIvSize + kSaltSize + kTagSize) {
		return std::nullopt;
	}
	const auto iv = data.left(kIvSize);
	const auto salt = data.mid(kIvSize, kSaltSize);
	const auto opened = Open(
		data.mid(kIvSize + kSaltSize),
		Key(password, salt),
		iv);
	if (!opened) {
		return std::nullopt;
	}
	return QString::fromUtf8(*opened);
}

QByteArray EncryptBytes(const QByteArray &data, const QString &password) {
	auto iv = QByteArray(kIvSize, Qt::Uninitialized);
	auto salt = QByteArray(kSaltSize, Qt::Uninitialized);
	if (RAND_bytes(reinterpret_cast<unsigned char*>(iv.data()), kIvSize) != 1
		|| RAND_bytes(
			reinterpret_cast<unsigned char*>(salt.data()),
			kSaltSize) != 1) {
		return QByteArray();
	}
	const auto sealed = Seal(data, Key(password, salt), iv);
	return sealed.isEmpty() ? QByteArray() : (salt + iv + sealed);
}

std::optional<QByteArray> DecryptBytes(
		const QByteArray &data,
		const QString &password) {
	if (data.size() < kSaltSize + kIvSize + kTagSize) {
		return std::nullopt;
	}
	const auto salt = data.left(kSaltSize);
	const auto iv = data.mid(kSaltSize, kIvSize);
	return Open(data.mid(kSaltSize + kIvSize), Key(password, salt), iv);
}

QString EncryptedNoteHint(const QByteArray &file) {
	return Parse(file).value(u"hint"_q).toString();
}

void SetPasswordBox(
		not_null<Ui::GenericBox*> box,
		QString title,
		Fn<void(QString password, QString hint)> done) {
	box->setTitle(rpl::single(title));
	box->setWidth(st::boxWidth);
	Ui::AddDividerText(
		box->verticalLayout(),
		rpl::single(u"Without the password the note can't be read, by anyone. "
			"Older versions of it stay readable in the history only until "
			"you encrypt: then they are deleted. Obsidian opens it with "
			"the Meld Encrypt plugin."_q));
	Ui::AddSkip(box->verticalLayout());
	const auto password = AddPasswordField(box, u"Password"_q);
	const auto repeat = AddPasswordField(box, u"Repeat the password"_q);
	const auto hint = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		rpl::single(u"Hint (optional, not secret)"_q)));
	const auto error = box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		QString(),
		st::boxDividerLabel));
	const auto submit = [=] {
		const auto value = password->getLastText();
		if (value.size() < 4) {
			error->setText(u"The password is too short."_q);
			password->showError();
			return;
		} else if (value != repeat->getLastText()) {
			error->setText(u"The passwords don't match."_q);
			repeat->showError();
			return;
		}
		const auto weak = base::make_weak(box.get());
		done(value, hint->getLastText().trimmed());
		if (const auto strong = weak.get()) {
			strong->closeBox();
		}
	};
	QObject::connect(password, &Ui::MaskedInputField::submitted, [=] {
		repeat->setFocus();
	});
	QObject::connect(repeat, &Ui::MaskedInputField::submitted, [=] {
		submit();
	});
	box->setFocusCallback([=] { password->setFocusFast(); });
	box->addButton(rpl::single(u"Encrypt"_q), submit);
	box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
}

void UnlockBox(
		not_null<Ui::GenericBox*> box,
		QString title,
		QString hint,
		Fn<bool(QString password)> check) {
	box->setTitle(rpl::single(title));
	box->setWidth(st::boxWidth);
	if (!hint.isEmpty()) {
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			u"Hint: "_q + hint,
			st::boxLabel));
	}
	const auto password = AddPasswordField(box, u"Password"_q);
	const auto error = box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		QString(),
		st::boxDividerLabel));
	const auto submit = [=] {
		const auto weak = base::make_weak(box.get());
		if (check(password->getLastText())) {
			if (const auto strong = weak.get()) {
				strong->closeBox();
			}
		} else if (weak) {
			error->setText(u"Wrong password."_q);
			password->showError();
			password->selectAll();
		}
	};
	QObject::connect(password, &Ui::MaskedInputField::submitted, [=] {
		submit();
	});
	box->setFocusCallback([=] { password->setFocusFast(); });
	box->addButton(rpl::single(u"Open"_q), submit);
	box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
}

} // namespace Xogram::Notes
