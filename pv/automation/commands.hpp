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

#include <QDateTime>
#include <QJsonArray>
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

/// Whether the server can stream replies, for MCP progress and /events:
/// QHttpServerResponder's chunked writing arrived in Qt 6.8.
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
#define RISETIME_AUTOMATION_EVENTS 1
#else
#define RISETIME_AUTOMATION_EVENTS 0
#endif

extern const char *const InterfaceVersion;

extern const char *const ErrorInvalidRequest;
extern const char *const ErrorDeviceMissing;
extern const char *const ErrorDevice;
extern const char *const ErrorOutOfMemory;
extern const char *const ErrorLoadFailed;
extern const char *const ErrorExportFailed;
extern const char *const ErrorDecoder;
extern const char *const ErrorForbidden;

/**
 * Who runs a command: the token's name, its scopes and the folder that file
 * paths must lie in. An unrestricted caller (in-process use and tests) has
 * every scope and no folder.
 */
struct Caller
{
	QString token_id; ///< Empty for an unrestricted caller.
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

	/**
	 * Calls callback when the user closes a session, before it is stopped.
	 * The connection ends when context is destroyed. Hosts without a
	 * window never call it.
	 */
	/**
	 * Opens or raises the session's terminal view on the decoder's first
	 * output. False if there is no window or the decoder has no output.
	 */
	virtual bool show_terminal(std::shared_ptr<Session> session,
		const data::DecodeSignal *decoder)
	{
		(void)session;
		(void)decoder;
		return false;
	}

	/// All sessions the host knows of, the user's included.
	virtual std::vector<std::shared_ptr<Session>> all_sessions() const
	{
		return {};
	}

	/// True while any session the host knows of captures.
	virtual bool any_capturing() const
	{
		return false;
	}

	virtual void watch_closing(QObject *context,
		std::function<void (std::shared_ptr<Session>)> callback)
	{
		(void)context;
		(void)callback;
	}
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

	/// Progress of a command that waits. progress < 0: nothing countable;
	/// the reporter then counts time. total 0: unknown.
	struct Progress
	{
		double progress = -1;
		double total = 0;
		QString message;
	};
	typedef std::function<void (const Progress&)> ProgressReporter;
	/// Called about every ProgressInterval ms while a command waits; returns
	/// the reporter it replaces.
	ProgressReporter set_progress_reporter(const ProgressReporter &reporter);
	static const int ProgressInterval;

Q_SIGNALS:
	/**
	 * Something happened to a capture: capture_started, capture_state,
	 * capture_closed or decoder_output. data holds capture_id.
	 */
	void automation_event(const QString &type, const QJsonObject &data);

private:
	/// What is known about how a capture ended; shared with the handler of
	/// the session's state changes.
	struct EndFacts
	{
		bool ended = false;
		bool client_stop = false;  ///< stop_capture or close_capture
		bool window_stop = false;  ///< stopped by someone else
		bool closed_in_window = false;
		uint64_t samples = 0;
		/// Samples a software trigger kept (fewer when it fired before its
		/// before time was recorded); 0: requested_samples applies.
		uint64_t kept_by_trigger = 0;
		QDateTime ended_at;
	};

	struct Capture
	{
		std::shared_ptr<Session> session; ///< Null once the capture is closed.
		std::shared_ptr<std::mutex> mutex;
		std::shared_ptr<QString> error;
		std::shared_ptr<EndFacts> end;
		std::map<int, std::shared_ptr<data::DecodeSignal>> decoders;
		std::map<int, QJsonObject> decoder_settings;
		/// Decoder ids count per capture from 1 and are not used twice.
		int next_decoder_id = 1;
		bool terminal_shown = false;
		bool software_trigger = false; ///< A pulse trigger in the session.
		int log_mark = 0; ///< Device library problems logged before the run.
		QString mode;
		QString owner;
		QString saved_path;
		/// start_capture's save_path, resolved: written when it ends.
		QString save_path;
		bool save_overwrite = false;
		/// start_capture's with_setup: whether a .pvs is written next to
		/// save_path. Not given: written when the capture has decoders.
		bool save_setup_given = false;
		bool save_setup = false;
		bool save_attempted = false;
		QString save_error; ///< Why writing save_path failed.
		QString saved_setup_path; ///< The .pvs written next to saved_path.
		QString setup_error; ///< Why the .pvs was not written.
		uint64_t requested_samples = 0;
		QDateTime created;
		QDateTime closed_at;
		QJsonObject summary; ///< describe() at closing time.
		/// The candidates of the last detect_protocols, for summaries.
		QJsonArray detected;
		/// What that call covered: channels, start_ms, end_ms, verified.
		/// Empty before the first call.
		QJsonObject detection;
	};

	typedef QJsonValue (Commands::*Handler)(const QJsonObject&, CommandError&);

	Capture* find_capture(const QJsonObject &parameters, CommandError &error,
		bool allow_closed = false);
	int register_capture(const std::shared_ptr<Session> &session,
		const QString &mode);
	void run_capture(Capture &capture);
	bool capture_finished(const Capture &capture) const;
	QString capture_error(const Capture &capture) const;
	/// The capture's error with the device library lines logged during it.
	QString capture_error_with_log(const Capture &capture) const;
	QString end_reason(const Capture &capture) const;
	/// For mode triggered: trigger_state ("armed", "triggered" or
	/// "not_triggered"), trigger_ms (where the trigger lies in the kept
	/// samples; -1 if not known) and the samples the capture will hold and
	/// holds so far, counted as it keeps them. False for other modes.
	bool trigger_progress(const Capture &capture, QString &trigger_state,
		double &trigger_ms, uint64_t &expected, uint64_t &done) const;
	QString state(const Capture &capture) const;
	QJsonObject describe(int id, const Capture &capture) const;
	void close_record(int id, Capture &capture, const QString &closed_by);
	/// Gives ids to the decoders a setup file brought into the capture's
	/// session and returns them as load_capture lists them.
	QJsonArray register_restored_decoders(Capture &capture);
	/// Records where a capture was saved, for the next runs' errors.
	void remember_saved(int id, const QString &path) const;
	/// Writes a capture that has ended to its save_path, once.
	void save_on_end(int id);
	/// Logs a capture whose samples are lost: still running or armed, or
	/// ended without being saved. how: what closes it.
	void log_if_lost(int id, const Capture &capture, const QString &how) const;
	void session_closing(std::shared_ptr<Session> session);
	/// Handles events until condition holds or timeout_ms passes, reporting
	/// progress (as progress() gives it, if given) to the progress reporter.
	bool wait_until(const std::function<bool ()> &condition, int timeout_ms,
		const std::function<Progress ()> &progress = std::function<Progress ()>()) const;
	/// Sends decoder_output events for a decoder, at most 4 a second.
	void watch_decoder(const std::shared_ptr<data::DecodeSignal> &signal);
	/// The capture_state event of a capture.
	QJsonObject state_event(int id) const;
	static uint64_t sample_count(const Session &session);
	/// Samples the session holds: fewer than sample_count() while a ring
	/// buffer drops the oldest ones.
	static uint64_t held_samples(const Session &session);
	static uint64_t memory_bytes(const Session &session);

	QJsonValue app_info(const QJsonObject &parameters, CommandError &error);
	QJsonValue list_devices(const QJsonObject &parameters, CommandError &error);
	QJsonValue start_capture(const QJsonObject &parameters, CommandError &error);
	QJsonValue stop_capture(const QJsonObject &parameters, CommandError &error);
	QJsonValue wait_capture(const QJsonObject &parameters, CommandError &error);
	QJsonValue list_captures(const QJsonObject &parameters, CommandError &error);
	QJsonValue capture_status(const QJsonObject &parameters, CommandError &error);
	QJsonValue list_files(const QJsonObject &parameters, CommandError &error);
	QJsonValue load_capture(const QJsonObject &parameters, CommandError &error);
	QJsonValue save_capture(const QJsonObject &parameters, CommandError &error);
	QJsonValue close_capture(const QJsonObject &parameters, CommandError &error);
	QJsonValue add_decoder(const QJsonObject &parameters, CommandError &error);
	QJsonValue remove_decoder(const QJsonObject &parameters, CommandError &error);
	QJsonValue export_raw_data(const QJsonObject &parameters, CommandError &error);
	QJsonValue export_decoder_table(const QJsonObject &parameters,
		CommandError &error);
	QJsonValue get_decoder_rows(const QJsonObject &parameters,
		CommandError &error);
	QJsonValue get_decoder_text(const QJsonObject &parameters,
		CommandError &error);
	QJsonValue export_decoder_output(const QJsonObject &parameters,
		CommandError &error);
	QJsonValue show_terminal(const QJsonObject &parameters, CommandError &error);
	QJsonValue list_decoders(const QJsonObject &parameters, CommandError &error);
	QJsonValue measure(const QJsonObject &parameters, CommandError &error);
	QJsonValue find_pattern(const QJsonObject &parameters, CommandError &error);
	QJsonValue summarize_capture(const QJsonObject &parameters,
		CommandError &error);
	QJsonValue detect_protocols(const QJsonObject &parameters,
		CommandError &error);
	QJsonValue analyze_channels(const QJsonObject &parameters,
		CommandError &error);

	std::shared_ptr<data::DecodeSignal> find_decoder(const Capture &capture,
		const QJsonObject &parameters, CommandError &error) const;
	/**
	 * When the capture has ended, waits until the decoder has decoded all
	 * of it; a running capture is read as far as it is decoded. complete
	 * tells whether everything is decoded.
	 */
	bool wait_for_decoder(const Capture &capture,
		const std::shared_ptr<data::DecodeSignal> &signal, bool &complete,
		CommandError &error) const;
	/// start_ms and end_ms as samples; end is the largest value if not given.
	bool sample_range(const Capture &capture, const QJsonObject &parameters,
		uint64_t &start, uint64_t &end, CommandError &error) const;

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
	ProgressReporter progress_reporter_;
	QString instance_id_;
	int first_capture_id_;
	int next_capture_id_;
};

} // namespace automation
} // namespace pv

#endif // RISETIME_PV_AUTOMATION_COMMANDS_HPP
