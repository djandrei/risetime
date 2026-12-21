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

#include "server.hpp"

#include <QHostAddress>
#include <QHttpServer>
#include <QHttpServerRequest>
#include <QHttpServerResponder>
#include <QHttpServerResponse>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>

#include "tokenstore.hpp"

namespace pv {
namespace automation {

static QString method_name(QHttpServerRequest::Method method)
{
	switch (method) {
	case QHttpServerRequest::Method::Get:
		return "GET";
	case QHttpServerRequest::Method::Post:
		return "POST";
	case QHttpServerRequest::Method::Put:
		return "PUT";
	case QHttpServerRequest::Method::Delete:
		return "DELETE";
	case QHttpServerRequest::Method::Options:
		return "OPTIONS";
	default:
		return "OTHER";
	}
}

static HttpRequest convert(const QHttpServerRequest &request)
{
	HttpRequest converted;
	converted.method = method_name(request.method());
	converted.path = request.url().path();
	converted.body = request.body();
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
	// Since Qt 6.8 headers() returns QHttpHeaders instead of a list of pairs.
	for (const auto &header : request.headers().toListOfPairs())
#else
	for (const auto &header : request.headers())
#endif
		converted.headers[header.first.toLower()] = header.second;
	return converted;
}

#if RISETIME_AUTOMATION_EVENTS
/**
 * A reply through QHttpServerResponder, which may outlive the route
 * handler. The responder cannot tell whether the client is still there, so
 * the request's connection is found among the HTTP server's sockets by its
 * port.
 */
class ResponderSink : public StreamSink
{
public:
	ResponderSink(QHttpServerResponder &&responder, QTcpSocket *socket) :
		responder_(std::move(responder)),
		socket_(socket)
	{
	}

	void respond(const HttpResponse &response) override
	{
		QHttpHeaders headers;
		headers.append(QHttpHeaders::WellKnownHeader::ContentType,
			response.content_type);
		for (const auto &header : response.headers)
			headers.append(header.first, header.second);
		responder_.write(response.body, headers,
			(QHttpServerResponder::StatusCode)response.status);
	}

	void begin(const QByteArray &content_type) override
	{
		QHttpHeaders headers;
		headers.append(QHttpHeaders::WellKnownHeader::ContentType, content_type);
		headers.append(QHttpHeaders::WellKnownHeader::CacheControl, "no-cache");
		responder_.writeBeginChunked(headers);
	}

	void write(const QByteArray &data) override
	{
		if (!closed())
			responder_.writeChunk(data);
	}

	void end() override
	{
		if (!closed())
			responder_.writeEndChunked(QByteArray());
	}

	bool closed() const override
	{
		return !socket_ || (socket_->state() != QAbstractSocket::ConnectedState);
	}

private:
	QHttpServerResponder responder_;
	QPointer<QTcpSocket> socket_;
};
#endif

Server::Server(DeviceManager &device_manager, SessionHost &host,
	TokenStore &tokens, QObject *parent) :
	QObject(parent),
	commands_(device_manager, host),
	handler_(commands_, tokens, 0),
	http_server_(new QHttpServer(this)),
	port_(0)
{
#if RISETIME_AUTOMATION_EVENTS
	const auto route = [this](const QHttpServerRequest &request,
		QHttpServerResponder &responder) {
		// Qt moves accepted sockets below the HTTP server's own objects.
		QTcpSocket *socket = nullptr;
		for (QTcpSocket *candidate : http_server_->findChildren<QTcpSocket*>())
			if (candidate->peerPort() == request.remotePort())
				socket = candidate;
		if (!socket)
			qWarning() << "Automation: the connection of a request was not found";
		handler_.handle(convert(request),
			std::make_shared<ResponderSink>(std::move(responder), socket));
	};

	http_server_->route("/rpc", route);
	http_server_->route("/mcp", route);
	http_server_->route("/events", route);
#else
	const auto route = [this](const QHttpServerRequest &request) {
		const HttpResponse response = handler_.handle(convert(request));
		QHttpServerResponse reply(response.content_type, response.body,
			(QHttpServerResponse::StatusCode)response.status);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
		QHttpHeaders headers = reply.headers();
		for (const auto &header : response.headers)
			headers.append(header.first, header.second);
		reply.setHeaders(std::move(headers));
#else
		for (const auto &header : response.headers)
			reply.setHeader(header.first, header.second);
#endif
		return reply;
	};

	http_server_->route("/rpc", route);
	http_server_->route("/mcp", route);
#endif
}

Server::~Server()
{
}

bool Server::listen(quint16 port)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
	// Qt 6.8 removed QHttpServer::listen(); the server is bound to a
	// listening QTcpServer instead.
	QTcpServer *tcp_server = new QTcpServer(http_server_);
	if (!tcp_server->listen(QHostAddress::LocalHost, port) ||
		!http_server_->bind(tcp_server)) {
		delete tcp_server;
		port_ = 0;
	} else
		port_ = tcp_server->serverPort();
#else
	port_ = http_server_->listen(QHostAddress::LocalHost, port);
#endif
	handler_.set_port(port_);

	return port_ != 0;
}

quint16 Server::port() const
{
	return port_;
}

} // namespace automation
} // namespace pv
