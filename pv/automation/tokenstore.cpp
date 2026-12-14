/*
 * This file is part of the Risetime project.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://www.gnu.org/licenses/>.
 */

#include "tokenstore.hpp"

#include <algorithm>

#include <QCryptographicHash>
#include <QRandomGenerator>
#include <QSettings>
#include <QUuid>

namespace pv {
namespace automation {

const char *const ScopeRead = "read";
const char *const ScopeCapture = "capture";
const char *const ScopeFiles = "files";

const char *const TokenStore::SecretPrefix = "rt_";
const int TokenStore::SecretLength = 46; // "rt_" + 43 base64url characters

static const int RandomBytes = 32;
static const int PrefixLength = 8;
static const int LastUsedSaveInterval = 60; // seconds

static const char *const SettingsArray = "Automation/tokens";

TokenStore::TokenStore(QObject *parent) :
	QObject(parent)
{
	load();
}

TokenStore& TokenStore::global()
{
	static TokenStore store;
	return store;
}

QStringList TokenStore::all_scopes()
{
	return {ScopeRead, ScopeCapture, ScopeFiles};
}

QString TokenStore::generate_secret()
{
	QByteArray bytes(RandomBytes, Qt::Uninitialized);
	QRandomGenerator::system()->fillRange(
		reinterpret_cast<quint32*>(bytes.data()), RandomBytes / sizeof(quint32));

	return QString(SecretPrefix) + QString::fromLatin1(bytes.toBase64(
		QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QString TokenStore::hash(const QString &secret)
{
	return QString::fromLatin1(QCryptographicHash::hash(secret.toUtf8(),
		QCryptographicHash::Sha256).toHex());
}

bool TokenStore::well_formed(const QString &secret)
{
	if ((secret.size() != SecretLength) || !secret.startsWith(SecretPrefix))
		return false;

	for (const QChar c : secret.mid(QString(SecretPrefix).size()))
		if (!(((c >= 'A') && (c <= 'Z')) || ((c >= 'a') && (c <= 'z')) ||
			((c >= '0') && (c <= '9')) || (c == '-') || (c == '_')))
			return false;

	return true;
}

static QString prefix_of(const QString &secret)
{
	return secret.mid(QString(TokenStore::SecretPrefix).size(), PrefixLength);
}

QString TokenStore::create(const QString &name, const QStringList &scopes,
	const QString &folder, const QDateTime &expires, QString *id)
{
	const QString secret = generate_secret();

	TokenInfo info;
	info.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
	info.name = name;
	info.prefix = prefix_of(secret);
	info.hash = hash(secret);
	info.scopes = scopes;
	info.folder = folder;
	info.created = QDateTime::currentDateTimeUtc();
	info.expires = expires;
	tokens_.push_back(info);

	if (id)
		*id = info.id;

	save();
	changed();
	return secret;
}

QString TokenStore::regenerate(const QString &id)
{
	TokenInfo *const info = find_entry(id);
	if (!info || info->ephemeral)
		return QString();

	const QString secret = generate_secret();
	info->prefix = prefix_of(secret);
	info->hash = hash(secret);
	info->last_used = QDateTime();

	save();
	changed();
	return secret;
}

bool TokenStore::update(const QString &id, const QString &name,
	const QStringList &scopes, const QString &folder, const QDateTime &expires)
{
	TokenInfo *const info = find_entry(id);
	if (!info || info->ephemeral)
		return false;

	info->name = name;
	info->scopes = scopes;
	info->folder = folder;
	info->expires = expires;

	save();
	changed();
	return true;
}

bool TokenStore::set_enabled(const QString &id, bool enabled)
{
	TokenInfo *const info = find_entry(id);
	if (!info || info->ephemeral)
		return false;

	info->enabled = enabled;

	save();
	changed();
	return true;
}

bool TokenStore::remove(const QString &id)
{
	const auto entry = std::find_if(tokens_.begin(), tokens_.end(),
		[&](const TokenInfo &info) { return info.id == id; });
	if ((entry == tokens_.end()) || entry->ephemeral)
		return false;

	tokens_.erase(entry);

	save();
	changed();
	return true;
}

bool TokenStore::add_ephemeral(const QString &secret, const QString &name,
	const QStringList &scopes, const QString &folder)
{
	if (!well_formed(secret))
		return false;

	TokenInfo info;
	info.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
	info.name = name;
	info.prefix = prefix_of(secret);
	info.hash = hash(secret);
	info.scopes = scopes;
	info.folder = folder;
	info.created = QDateTime::currentDateTimeUtc();
	info.ephemeral = true;
	tokens_.push_back(info);

	changed();
	return true;
}

std::vector<TokenInfo> TokenStore::tokens() const
{
	return tokens_;
}

bool TokenStore::find(const QString &id, TokenInfo &info) const
{
	for (const TokenInfo &entry : tokens_)
		if (entry.id == id) {
			info = entry;
			return true;
		}

	return false;
}

int TokenStore::usable_count() const
{
	const QDateTime now = QDateTime::currentDateTimeUtc();
	int count = 0;

	for (const TokenInfo &info : tokens_)
		if (info.enabled && (!info.expires.isValid() || (info.expires > now)))
			count++;

	return count;
}

// Compares every stored hash in full, so the time taken does not depend on
// how much of a guessed secret is right.
static bool same_hash(const QString &a, const QString &b)
{
	const QByteArray x = a.toLatin1(), y = b.toLatin1();
	if (x.size() != y.size())
		return false;

	unsigned char difference = 0;
	for (int i = 0; i < x.size(); i++)
		difference |= (unsigned char)(x[i] ^ y[i]);

	return difference == 0;
}

TokenStore::Check TokenStore::check(const QString &secret, TokenInfo &info)
{
	if (secret.isEmpty())
		return Check::Missing;
	if (!well_formed(secret))
		return Check::Malformed;

	const QString given = hash(secret);
	TokenInfo *match = nullptr;
	for (TokenInfo &entry : tokens_)
		if (same_hash(entry.hash, given))
			match = &entry;

	if (!match)
		return Check::Unknown;

	const QDateTime now = QDateTime::currentDateTimeUtc();
	if (!match->enabled)
		return Check::Disabled;
	if (match->expires.isValid() && (match->expires <= now))
		return Check::Expired;

	const bool save_now = !match->ephemeral && (!match->last_used.isValid() ||
		(match->last_used.secsTo(now) >= LastUsedSaveInterval));
	if (save_now || match->ephemeral)
		match->last_used = now;
	if (save_now) {
		save();
		changed();
	}

	info = *match;
	return Check::Valid;
}

QString TokenStore::describe(Check result)
{
	switch (result) {
	case Check::Valid:
		return tr("The token is valid.");
	case Check::Missing:
		return tr("An automation token is required: send the header "
			"\"Authorization: Bearer <token>\". Tokens are created on the "
			"Automation page of the Risetime settings.");
	case Check::Malformed:
		return tr("The Authorization header does not hold a Risetime token "
			"(\"Bearer rt_...\").");
	case Check::Unknown:
	case Check::Disabled:
	case Check::Expired:
		// The same text for all three, so a caller cannot tell which
		// secrets exist.
		return tr("The token is not valid: it is unknown, disabled or "
			"expired.");
	}

	return QString();
}

TokenInfo* TokenStore::find_entry(const QString &id)
{
	for (TokenInfo &entry : tokens_)
		if (entry.id == id)
			return &entry;

	return nullptr;
}

void TokenStore::load()
{
	QSettings settings;
	const int count = settings.beginReadArray(SettingsArray);

	for (int i = 0; i < count; i++) {
		settings.setArrayIndex(i);

		TokenInfo info;
		info.id = settings.value("id").toString();
		info.name = settings.value("name").toString();
		info.prefix = settings.value("prefix").toString();
		info.hash = settings.value("hash").toString();
		info.scopes = settings.value("scopes").toStringList();
		info.folder = settings.value("folder").toString();
		info.created = settings.value("created").toDateTime();
		info.expires = settings.value("expires").toDateTime();
		info.last_used = settings.value("last_used").toDateTime();
		info.enabled = settings.value("enabled", true).toBool();

		if (!info.id.isEmpty() && (info.hash.size() == 64))
			tokens_.push_back(info);
	}

	settings.endArray();
}

void TokenStore::save() const
{
	QSettings settings;
	settings.remove(SettingsArray);
	settings.beginWriteArray(SettingsArray);

	int index = 0;
	for (const TokenInfo &info : tokens_) {
		if (info.ephemeral)
			continue;

		settings.setArrayIndex(index++);
		settings.setValue("id", info.id);
		settings.setValue("name", info.name);
		settings.setValue("prefix", info.prefix);
		settings.setValue("hash", info.hash);
		settings.setValue("scopes", info.scopes);
		settings.setValue("folder", info.folder);
		settings.setValue("created", info.created);
		settings.setValue("expires", info.expires);
		settings.setValue("last_used", info.last_used);
		settings.setValue("enabled", info.enabled);
	}

	settings.endArray();
}

} // namespace automation
} // namespace pv
