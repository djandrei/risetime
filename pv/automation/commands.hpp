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

#ifndef RISETIME_PV_AUTOMATION_COMMANDS_HPP
#define RISETIME_PV_AUTOMATION_COMMANDS_HPP

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QString>
#include <QStringList>

namespace pv {

class DeviceManager;
class Session;

namespace data {
class DecodeSignal;
}

namespace automation {

extern const char *const InterfaceVersion;

extern const char *const ErrorInvalidRequest;
extern const char *const ErrorDeviceMissing;
extern const char *const ErrorDevice;
extern const char *const ErrorOutOfMemory;
extern const char *const ErrorLoadFailed;
extern const char *const ErrorExportFailed;
extern const char *const ErrorForbidden;

/**
 * Who runs a command: the token's name, its scopes and the folder that file
 * paths must lie in. An unrestricted caller (in-process use and tests) has
 * every scope and no folder.
 */
struct Caller
{
	QString name;
	QStringList scopes;
	QString folder;
	bool restricted = true;

	static Caller unrestricted();
	bool has_scope(const QString &scope) const;
};

struct Parameter
{
	QString name;
	QString type;
	bool required;
	QString description;
	QStringList allowed;
};

struct Command
{
	QString name;
	QString description;
	std::vector<Parameter> parameters;
};

struct CommandError
{
	QString error_class;
	QString message;

	bool failed() const { return !error_class.isEmpty(); }
};

class SessionHost
{
public:
	virtual ~SessionHost() = default;

	virtual std::shared_ptr<Session> create_session() = 0;
	virtual void close_session(std::shared_ptr<Session> session) = 0;
};

class Commands : public QObject
{
	Q_OBJECT

public:
	Commands(DeviceManager &device_manager, SessionHost &host);
	~Commands();

	static const std::vector<Command>& commands();
	static const Command* find_command(const QString &name);
	/// The token scope a command needs.
	static QString scope_of(const QString &name);
	static QJsonObject input_schema(const Command &command);
	static bool validate(const Command &command, const QJsonObject &parameters,
		CommandError &error);

	/// Runs a command as an unrestricted caller.
	QJsonValue execute(const QString &name, const QJsonObject &parameters,
		CommandError &error);
	QJsonValue execute(const QString &name, const QJsonObject &parameters,
		CommandError &error, const Caller &caller);

private:
	struct Capture
	{
		std::shared_ptr<Session> session;
		std::shared_ptr<std::mutex> mutex;
		std::shared_ptr<QString> error;
		std::shared_ptr<bool> ended;
		std::map<int, std::shared_ptr<data::DecodeSignal>> decoders;
	};

	typedef QJsonValue (Commands::*Handler)(const QJsonObject&, CommandError&);

	Capture* find_capture(const QJsonObject &parameters, CommandError &error);
	int register_capture(const std::shared_ptr<Session> &session);
	void run_capture(Capture &capture);
	bool capture_finished(const Capture &capture) const;
	QString capture_error(const Capture &capture) const;
	static bool wait_until(const std::function<bool ()> &condition, int timeout_ms);
	static uint64_t sample_count(const Session &session);

	QJsonValue app_info(const QJsonObject &parameters, CommandError &error);
	QJsonValue list_devices(const QJsonObject &parameters, CommandError &error);
	QJsonValue start_capture(const QJsonObject &parameters, CommandError &error);
	QJsonValue stop_capture(const QJsonObject &parameters, CommandError &error);
	QJsonValue wait_capture(const QJsonObject &parameters, CommandError &error);
	QJsonValue load_capture(const QJsonObject &parameters, CommandError &error);
	QJsonValue save_capture(const QJsonObject &parameters, CommandError &error);
	QJsonValue close_capture(const QJsonObject &parameters, CommandError &error);
	QJsonValue add_decoder(const QJsonObject &parameters, CommandError &error);
	QJsonValue remove_decoder(const QJsonObject &parameters, CommandError &error);
	QJsonValue export_raw_data(const QJsonObject &parameters, CommandError &error);
	QJsonValue export_decoder_table(const QJsonObject &parameters,
		CommandError &error);

	bool configure_capture(Capture &capture, const QJsonObject &parameters,
		CommandError &error);

	enum class PathUse { Read, Write };
	/**
	 * Resolves a file path given by the caller. For a restricted caller the
	 * path must lie in the caller's folder; relative paths are taken from
	 * there. An existing file is only written when overwrite is true.
	 */
	bool resolve_path(const QString &path, PathUse use, bool overwrite,
		QString &resolved, CommandError &error) const;

private:
	DeviceManager &device_manager_;
	SessionHost &host_;
	std::map<QString, Handler> handlers_;
	std::map<int, Capture> captures_;
	Caller caller_;
	int next_capture_id_;
	int next_decoder_id_;
};

} // namespace automation
} // namespace pv

#endif // RISETIME_PV_AUTOMATION_COMMANDS_HPP
