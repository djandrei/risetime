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

#include <memory>
#include <vector>

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QString>
#include <QTimer>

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

/**
 * Where a reply goes when it may stream: either one whole response, or a
 * response begun and then written in parts (server-sent events).
 */
class StreamSink
{
public:
	virtual ~StreamSink() = default;

	virtual void respond(const HttpResponse &response) = 0;
	virtual void begin(const QByteArray &content_type) = 0;
	virtual void write(const QByteArray &data) = 0;
	virtual void end() = 0;
	/// True once the client has gone.
	virtual bool closed() const = 0;
};

class RequestHandler
{
public:
	static const qint64 MaxBodySize;
	/// Open /events streams one token may have.
	static const int MaxEventStreams;
	/// A comment sent on idle event streams, in ms.
	static const int KeepAliveInterval;

	RequestHandler(Commands &commands, TokenStore &tokens, quint16 port);

	void set_port(quint16 port);

	/// Answers a request at once. /events needs the streaming form.
	HttpResponse handle(const HttpRequest &request);
	/**
	 * Answers a request through sink: GET /events as an event stream, an
	 * MCP tools/call that asks for progress as an event stream of progress
	 * notifications ending with the result, anything else as one response.
	 */
	void handle(const HttpRequest &request,
		const std::shared_ptr<StreamSink> &sink);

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

	void open_events(const HttpRequest &request,
		const std::shared_ptr<StreamSink> &sink);
	void publish(const QString &type, const QJsonObject &data);
	/// Forgets event streams whose client has gone.
	void prune_events();

private:
	/// The streaming form of the request being handled.
	struct Streaming
	{
		std::shared_ptr<StreamSink> sink;
		bool accepts_events = false;
		bool begun = false;
	};

	struct EventStream
	{
		std::shared_ptr<StreamSink> sink;
		QString token_id;
	};

	Commands &commands_;
	TokenStore &tokens_;
	quint16 port_;
	Streaming *streaming_ = nullptr;
	std::vector<EventStream> event_streams_;
	/// Owns the connection to Commands' events and the keep-alive timer, so
	/// that both end with the handler.
	QObject context_;
	QTimer keep_alive_;
};

} // namespace automation
} // namespace pv

#endif // RISETIME_PV_AUTOMATION_REQUESTHANDLER_HPP
