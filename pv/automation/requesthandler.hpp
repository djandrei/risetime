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

#ifndef RISETIME_PV_AUTOMATION_REQUESTHANDLER_HPP
#define RISETIME_PV_AUTOMATION_REQUESTHANDLER_HPP

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QPair>
#include <QString>

#include "commands.hpp"

namespace pv {
namespace automation {

class TokenStore;

extern const char *const McpProtocolVersion;
extern const char *const McpLegacyProtocolVersion;
extern const quint16 DefaultPort;

struct HttpRequest
{
	QString method;
	QString path;
	QMap<QByteArray, QByteArray> headers;
	QByteArray body;
};

struct HttpResponse
{
	int status;
	QByteArray content_type;
	QByteArray body;
	QList< QPair<QByteArray, QByteArray> > headers;
};

class RequestHandler
{
public:
	static const qint64 MaxBodySize;

	RequestHandler(Commands &commands, TokenStore &tokens, quint16 port);

	void set_port(quint16 port);

	HttpResponse handle(const HttpRequest &request);

private:
	bool rejected(const HttpRequest &request, HttpResponse &response) const;
	bool authenticate(const HttpRequest &request, Caller &caller,
		HttpResponse &response);
	QJsonObject handle_rpc(const QJsonObject &message, const Caller &caller,
		bool &respond);
	QJsonObject handle_mcp(const HttpRequest &request,
		const QJsonObject &message, const Caller &caller, bool &respond,
		int &status);
	QJsonObject handle_modern_mcp(const HttpRequest &request,
		const QJsonObject &message, const Caller &caller, bool &respond,
		int &status);
	QJsonObject call_tool(const QJsonValue &id, const QJsonObject &params,
		const Caller &caller, bool modern);
	QJsonObject list_tools(const Caller &caller, bool modern) const;
	QJsonObject list_resources(const QJsonValue &id, const Caller &caller,
		bool modern);
	QJsonObject list_resource_templates(const QJsonValue &id,
		const Caller &caller, bool modern) const;
	QJsonObject read_resource(const QJsonValue &id, const QJsonObject &params,
		const Caller &caller, bool modern);
	QJsonObject list_prompts(const QJsonValue &id, bool modern) const;
	QJsonObject get_prompt(const QJsonValue &id, const QJsonObject &params,
		bool modern) const;

private:
	Commands &commands_;
	TokenStore &tokens_;
	quint16 port_;
};

} // namespace automation
} // namespace pv

#endif // RISETIME_PV_AUTOMATION_REQUESTHANDLER_HPP
