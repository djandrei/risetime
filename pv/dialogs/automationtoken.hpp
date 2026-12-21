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

#ifndef RISETIME_PV_DIALOGS_AUTOMATIONTOKEN_HPP
#define RISETIME_PV_DIALOGS_AUTOMATIONTOKEN_HPP

#include <QDateTime>
#include <QDialog>
#include <QStringList>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QDateEdit;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QTableWidgetItem;

namespace pv {

namespace automation {
class TokenStore;
struct TokenInfo;
}

namespace dialogs {

/// Name, scopes, folder and expiry of a new or existing automation token.
class TokenEditDialog : public QDialog
{
	Q_OBJECT

public:
	/// Expiry choices, in the order of the combo box.
	enum Expiry { Never, Days7, Days30, Days90, OnDate };

	explicit TokenEditDialog(QWidget *parent = nullptr);
	TokenEditDialog(const automation::TokenInfo &info, QWidget *parent = nullptr);

	static QString default_folder();

	QString name() const;
	QStringList scopes() const;
	QString folder() const;
	QDateTime expires() const;

	/// Checks the fields and creates the folder; empty if all is well.
	QString check_and_prepare();

public Q_SLOTS:
	void accept() override;

private Q_SLOTS:
	void on_browse();
	void on_expiry_changed(int index);

private:
	void build();

private:
	QLineEdit *name_;
	QCheckBox *read_, *capture_, *files_;
	QLineEdit *folder_;
	QComboBox *expiry_;
	QDateEdit *date_;
	QLabel *problem_;
};

/// Shows a token secret once, with buttons that copy it into the clipboard.
class TokenSecretDialog : public QDialog
{
	Q_OBJECT

public:
	TokenSecretDialog(const QString &name, const QString &secret, int port,
		QWidget *parent = nullptr);

	static QString claude_command(const QString &secret, int port);
	/// The common mcpServers configuration of MCP clients, as JSON.
	static QString mcp_configuration(const QString &secret, int port);
	static QString curl_command(const QString &secret, int port);

	QString secret() const;

private:
	QString secret_;
};

/**
 * Asks for a new token's settings, creates it and shows its secret. Returns
 * the secret, or an empty string when the user cancels.
 */
QString create_token_interactively(automation::TokenStore &store, int port,
	QWidget *parent);

/**
 * The bar the main window shows when the automation server runs and no
 * token exists yet: it offers to create one. It hides itself once a usable
 * token exists, and "Don't ask again" is saved in the settings.
 */
class AutomationOffer : public QWidget
{
	Q_OBJECT

public:
	static const char *const DismissedKey;

	AutomationOffer(automation::TokenStore &store, int port,
		QWidget *parent = nullptr);

	/// True when the store has no usable token and the offer was not
	/// dismissed for good.
	static bool wanted(const automation::TokenStore &store);

public Q_SLOTS:
	void on_create();
	void on_not_now();
	void on_never();

private Q_SLOTS:
	void on_store_changed();

private:
	automation::TokenStore &store_;
	const int port_;
};

/// The token table of the Automation settings page.
class TokenManager : public QWidget
{
	Q_OBJECT

public:
	TokenManager(automation::TokenStore &store, int port,
		QWidget *parent = nullptr);

	QTableWidget* table() const;

public Q_SLOTS:
	void refresh();
	void on_new();
	void on_edit();
	void on_regenerate();
	void on_delete();

private Q_SLOTS:
	void on_item_changed(QTableWidgetItem *item);
	void update_buttons();

private:
	QString selected_id() const;
	bool selected_info(automation::TokenInfo &info) const;

private:
	automation::TokenStore &store_;
	const int port_;
	QTableWidget *table_;
	QPushButton *new_, *edit_, *regenerate_, *delete_;
	bool refreshing_;
};

} // namespace dialogs
} // namespace pv

#endif // RISETIME_PV_DIALOGS_AUTOMATIONTOKEN_HPP
