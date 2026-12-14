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

#ifndef RISETIME_PV_AUTOMATION_TOKENSTORE_HPP
#define RISETIME_PV_AUTOMATION_TOKENSTORE_HPP

#include <vector>

#include <QDateTime>
#include <QObject>
#include <QString>
#include <QStringList>

namespace pv {
namespace automation {

extern const char *const ScopeRead;
extern const char *const ScopeCapture;
extern const char *const ScopeFiles;

/**
 * One automation token. Only a SHA-256 hash of the secret is kept; the
 * secret itself is returned once, by create() and regenerate().
 */
struct TokenInfo
{
	QString id;
	QString name;
	QString prefix;
	QString hash;
	QStringList scopes;
	QString folder;
	QDateTime created;
	QDateTime expires;   ///< Invalid: never expires.
	QDateTime last_used; ///< Invalid: never used.
	bool enabled = true;
	bool ephemeral = false; ///< Given on the command line; not saved.
};

/**
 * The automation tokens, saved in the application settings under
 * Automation/tokens. Every change is saved at once and announced with
 * changed(), so a running server checks requests against the current set.
 */
class TokenStore : public QObject
{
	Q_OBJECT

public:
	enum class Check { Valid, Missing, Malformed, Unknown, Expired, Disabled };

	static const char *const SecretPrefix;
	static const int SecretLength;

	explicit TokenStore(QObject *parent = nullptr);

	/// The store shared by the automation server and the settings dialog.
	static TokenStore& global();

	static QStringList all_scopes();
	static QString generate_secret();
	static QString hash(const QString &secret);
	static bool well_formed(const QString &secret);

	/// Adds a token and returns its secret.
	QString create(const QString &name, const QStringList &scopes,
		const QString &folder, const QDateTime &expires, QString *id = nullptr);
	/// Replaces the secret of a token and returns the new one; empty if the
	/// token does not exist or is ephemeral.
	QString regenerate(const QString &id);
	bool update(const QString &id, const QString &name,
		const QStringList &scopes, const QString &folder,
		const QDateTime &expires);
	bool set_enabled(const QString &id, bool enabled);
	bool remove(const QString &id);

	/// Accepts a secret for this run only, without saving it.
	bool add_ephemeral(const QString &secret, const QString &name,
		const QStringList &scopes, const QString &folder);

	std::vector<TokenInfo> tokens() const;
	bool find(const QString &id, TokenInfo &info) const;
	int usable_count() const;

	/**
	 * Checks a secret. On Valid, info holds the token and its last-used
	 * time is updated.
	 */
	Check check(const QString &secret, TokenInfo &info);

	static QString describe(Check result);

Q_SIGNALS:
	void changed();

private:
	void load();
	void save() const;
	TokenInfo* find_entry(const QString &id);

private:
	std::vector<TokenInfo> tokens_;
};

} // namespace automation
} // namespace pv

#endif // RISETIME_PV_AUTOMATION_TOKENSTORE_HPP
