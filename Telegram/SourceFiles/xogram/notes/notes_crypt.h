// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Ui {
class GenericBox;
class PasswordInput;
} // namespace Ui

namespace Xogram::Notes {

// Notes under a password: "Name.mdenc", the whole-note format of the
// Obsidian plugin Meld Encrypt (version 2.0): JSON with a hint and the
// text sealed by AES-256-GCM with a key from PBKDF2-SHA512 (210000 rounds).
inline constexpr auto kEncryptedExtension = ".mdenc";

[[nodiscard]] bool IsEncryptedNote(const QString &rel);
[[nodiscard]] QByteArray EncryptNote(
	const QString &text,
	const QString &password,
	const QString &hint);
// Nothing on a wrong password or a broken file.
[[nodiscard]] std::optional<QString> DecryptNote(
	const QByteArray &file,
	const QString &password);
[[nodiscard]] QString EncryptedNoteHint(const QByteArray &file);

// Any bytes, same cipher: salt, iv, then the sealed data.
[[nodiscard]] QByteArray EncryptBytes(
	const QByteArray &data,
	const QString &password);
[[nodiscard]] std::optional<QByteArray> DecryptBytes(
	const QByteArray &data,
	const QString &password);

// A password field as a box row.
[[nodiscard]] not_null<Ui::PasswordInput*> AddPasswordField(
	not_null<Ui::GenericBox*> box,
	const QString &placeholder);

// Asks for the password (twice) and a hint.
void SetPasswordBox(
	not_null<Ui::GenericBox*> box,
	QString title,
	Fn<void(QString password, QString hint)> done);
// Asks for the password of a note; `check` returns false when it's wrong.
void UnlockBox(
	not_null<Ui::GenericBox*> box,
	QString title,
	QString hint,
	Fn<bool(QString password)> check);

} // namespace Xogram::Notes
