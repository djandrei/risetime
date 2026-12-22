##
## This file is part of the PulseView project.
##
## Copyright (C) 2012 Joel Holdsworth <joel@airwebreathe.org.uk>
## Copyright (C) 2012-2013 Alexandru Gagniuc <mr.nuke.me@gmail.com>
## Copyright (C) 2020 Soeren Apel <soeren@apelpie.net>
##
## This program is free software: you can redistribute it and/or modify
## it under the terms of the GNU General Public License as published by
## the Free Software Foundation, either version 2 of the License, or
## (at your option) any later version.
##
## This program is distributed in the hope that it will be useful,
## but WITHOUT ANY WARRANTY; without even the implied warranty of
## MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
## GNU General Public License for more details.
##
## You should have received a copy of the GNU General Public License
## along with this program.  If not, see <http://www.gnu.org/licenses/>.
##

cmake_minimum_required(VERSION 2.8.12...3.31.5)

project(risetime C CXX)

include(GNUInstallDirs)

# Let AUTOMOC and AUTOUIC process GENERATED files.
if(POLICY CMP0071)
	cmake_policy(SET CMP0071 NEW)
endif()

# Only interpret if() arguments as variables or keywords when unquoted.
if(POLICY CMP0054)
	cmake_policy(SET CMP0054 NEW)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/CMake")

#===============================================================================
#= User Options
#-------------------------------------------------------------------------------

option(DISABLE_WERROR "Build without -Werror" TRUE)
option(ENABLE_SIGNALS "Build with UNIX signals" TRUE)
option(ENABLE_STACKTRACE "Enable stack trace when crashing" FALSE)
option(ENABLE_DECODE "Build with libsigrokdecode" TRUE)
option(ENABLE_DSL "Build the DreamSourceLab device backend" FALSE)
set(DSL_FIRMWARE_DIR "" CACHE PATH "Directory with DreamSourceLab firmware files to install")
option(ENABLE_FLOW "Build with libsigrokflow" FALSE)
option(ENABLE_TESTS "Enable unit tests" FALSE)
option(ENABLE_AUTOMATION "Build the automation server (needs Qt6 HttpServer)" TRUE)
option(STATIC_PKGDEPS_LIBS "Statically link to (pkg-config) libraries" FALSE)
option(ENABLE_TS_UPDATE "Update .ts source files (Qt l10n)" FALSE)

if(WIN32)
	# On Windows/MinGW we need to statically link to libraries.
	# This option is user configurable, but enable it by default on win32.
	set(STATIC_PKGDEPS_LIBS TRUE)

	# Windows does not support UNIX signals.
	set(ENABLE_SIGNALS FALSE)
endif()

if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING
	"Choose the type of build (None, Debug, Release, RelWithDebInfo, MinSizeRel)."
	FORCE)
endif()

#===============================================================================
#= Documentation
#-------------------------------------------------------------------------------

add_subdirectory(manual)

#===============================================================================
#= Dependencies
#-------------------------------------------------------------------------------

include(CheckCSourceCompiles)
include(CheckCXXCompilerFlag)
include(CheckCXXSourceCompiles)
include(CMakePushCheckState)
include(memaccess)

find_package(PkgConfig)

if(CMAKE_VERSION VERSION_EQUAL "3.8.0" OR CMAKE_VERSION VERSION_GREATER "3.8.0")
	check_cxx_compiler_flag("-std=c++17" HAVE_STD_CXX_17)
	check_cxx_compiler_flag("-std=c++14" HAVE_STD_CXX_14)
	check_cxx_compiler_flag("-std=c++11" HAVE_STD_CXX_11)
	if(HAVE_STD_CXX_17)
		message(STATUS "Using C++17 for the application build")
		set(CMAKE_CXX_STANDARD 17)
		set(REQUIRED_STD_CXX_FLAGS "-std=c++17")
	elseif(HAVE_STD_CXX_14)
		message(STATUS "Using C++14 for the application build")
		set(CMAKE_CXX_STANDARD 14)
		set(REQUIRED_STD_CXX_FLAGS "-std=c++14")
	elseif(HAVE_STD_CXX_11)
		message(STATUS "Using C++11 for the application build")
		set(CMAKE_CXX_STANDARD 11)
		set(REQUIRED_STD_CXX_FLAGS "-std=c++11")
	else()
		message(FATAL_ERROR "Need modern C++, at least language standard 11")
	endif()
else()
	check_cxx_compiler_flag("-std=c++14" HAVE_STD_CXX_14)
	check_cxx_compiler_flag("-std=c++11" HAVE_STD_CXX_11)
	if(HAVE_STD_CXX_14)
		message(STATUS "Using C++14 for the application build")
		set(CMAKE_CXX_STANDARD 14)
		set(REQUIRED_STD_CXX_FLAGS "-std=c++14")
	elseif(HAVE_STD_CXX_11)
		message(STATUS "Using C++11 for the application build")
		set(CMAKE_CXX_STANDARD 11)
		set(REQUIRED_STD_CXX_FLAGS "-std=c++11")
	else()
		message(FATAL_ERROR "Need modern C++, at least language standard 11")
	endif()
endif()

list(APPEND PKGDEPS glib-2.0>=2.28.0)
list(APPEND PKGDEPS fftw3)
list(APPEND PKGDEPS libzip)

# Try to find the prefered glibmm-2.4. If not found then add glibmm-2.68
# to the dependency list.
pkg_check_modules(GLIBMM_2_4 glibmm-2.4>=2.28.0)
if(GLIBMM_2_4_FOUND)
	list(APPEND PKGDEPS glibmm-2.4>=2.28.0)
else()
	list(APPEND PKGDEPS glibmm-2.68>=2.68.0)
endif()

if(ENABLE_FLOW)
	list(APPEND PKGDEPS gstreamermm-1.0>=1.8.0)
	list(APPEND PKGDEPS libsigrokflow>=0.1.0)
endif()

set(LIBSR_CXX_BINDING "libsigrokcxx>=0.5.2")
list(APPEND PKGDEPS "${LIBSR_CXX_BINDING}")

if(ENABLE_DECODE)
	list(APPEND PKGDEPS libsigrokdecode>=0.5.2)
	list(APPEND PKGDEPS python3-embed)
endif()

if(ANDROID)
	list(APPEND PKGDEPS libsigrokandroidutils>=0.1.0)
endif()

pkg_check_modules(LIBSRCXX ${LIBSR_CXX_BINDING})
if(NOT LIBSRCXX_FOUND OR NOT LIBSRCXX_VERSION)
	message(FATAL_ERROR "libsigrok C++ bindings missing, check libsigrok's 'configure' output (missing dependencies?)")
endif()
pkg_check_modules(PKGDEPS REQUIRED ${PKGDEPS})

set(CMAKE_AUTOMOC TRUE)

# Check for Qt6, and check for Qt5 if Qt6 is not found. Qt6 comes first
# because the automation server, on by default, needs it.
set(QT_COMPONENTS Core Gui LinguistTools Widgets Svg)
find_package(Qt6 6.2 QUIET COMPONENTS Core)
if(Qt6_FOUND)
	find_package(Qt6 6.2 COMPONENTS ${QT_COMPONENTS} REQUIRED)
	message(STATUS "Qt version: ${Qt6_VERSION}")
else()
	find_package(Qt5 5.3 COMPONENTS ${QT_COMPONENTS} REQUIRED)
	message(STATUS "Qt version: ${Qt5_VERSION}")
endif()

if(WIN32)
	# MXE workaround: Use pkg-config to find Qt5 and Qt6 libs.
	# https://github.com/mxe/mxe/issues/1642
	# Not required (and doesn't work) on MSYS2.
	if(NOT DEFINED ENV{MSYSTEM})
		if(Qt5_FOUND)
			pkg_check_modules(QT5ALL REQUIRED Qt5Widgets>=5.3 Qt5Gui>=5.3 Qt5Svg>=5.3)
		else()
			pkg_check_modules(QT6ALL REQUIRED Qt6Widgets>=6.2 Qt6Gui>=6.2 Qt6Svg>=6.2)
		endif()
	endif()
endif()

if(Qt5_FOUND)
	set(QT_LIBRARIES Qt5::Gui Qt5::Widgets Qt5::Svg)
else()
	set(QT_LIBRARIES Qt6::Gui Qt6::Widgets Qt6::Svg)
endif()

if(ENABLE_AUTOMATION AND Qt5_FOUND)
	message(FATAL_ERROR "The automation server needs Qt 6.4 or later with the "
		"HttpServer module, but only Qt5 was found. Install Qt6 (Core, Gui, "
		"Widgets, Svg, LinguistTools, Network, HttpServer) or configure with "
		"-DENABLE_AUTOMATION=OFF.")
endif()

if(ENABLE_AUTOMATION)
	find_package(Qt6 6.4 COMPONENTS Network HttpServer REQUIRED)
	list(APPEND QT_LIBRARIES Qt6::Network Qt6::HttpServer)
endif()

set(BOOSTCOMPS filesystem serialization)
if(ENABLE_TESTS)
	list(APPEND BOOSTCOMPS unit_test_framework)
endif()

if(ENABLE_STACKTRACE)
	include(FindBacktrace)
	if (Backtrace_FOUND)
		set(_Boost_STACKTRACE_BACKTRACE_HEADERS "boost/stacktrace.hpp")
		list(APPEND BOOSTCOMPS stacktrace_backtrace)
	else()
		set(_Boost_STACKTRACE_BASIC_HEADERS     "boost/stacktrace.hpp")
		list(APPEND BOOSTCOMPS stacktrace_basic)
	endif()
	find_package(Boost 1.65.1 COMPONENTS ${BOOSTCOMPS} REQUIRED)
else()
	find_package(Boost 1.55 COMPONENTS ${BOOSTCOMPS} REQUIRED)
endif()

# Find the platform's thread library (needed for C++11 threads).
# This will set ${CMAKE_THREAD_LIBS_INIT} to the correct, OS-specific value.
find_package(Threads REQUIRED)

# Check for explicit link against libatomic
#
# Depending on the toolchain, linking a program using atomic functions may need
# "-latomic" explicitly passed to the linker
#
# This check first tests if atomics are available in the C-library, if not and
# libatomic exists, then it runs the same test with -latomic added to the
# linker flags.

# Helper for checking for atomics
function(check_working_cxx_atomics varname additional_lib)
	cmake_push_check_state()
	set(CMAKE_REQUIRED_FLAGS "${REQUIRED_STD_CXX_FLAGS}")
	set(CMAKE_REQUIRED_LIBRARIES "${additional_lib}")
	set(CMAKE_REQUIRED_QUIET 1)
	CHECK_CXX_SOURCE_COMPILES("
#include <atomic>
std::atomic<int> x;
int main() {
	return std::atomic_fetch_add_explicit(&x, 1, std::memory_order_seq_cst);
}
" ${varname})
	cmake_pop_check_state()
endfunction(check_working_cxx_atomics)

# First check if atomics work without the library.
# If not, check if the library exists, and atomics work with it.
check_working_cxx_atomics(HAVE_CXX_ATOMICS_WITHOUT_LIB "")
if(HAVE_CXX_ATOMICS_WITHOUT_LIB)
	message(STATUS "Atomics provided by the C-library - yes")
else()
	message(STATUS "Atomics provided by the C-library - no")
	find_library(LIBATOMIC_LIBRARY NAMES atomic PATH_SUFFIXES lib)
	if(LIBATOMIC_LIBRARY)
		check_working_cxx_atomics(HAVE_CXX_ATOMICS_WITH_LIB "${LIBATOMIC_LIBRARY}")
		if (HAVE_CXX_ATOMICS_WITH_LIB)
			message(STATUS "Atomics provided by libatomic - yes")
		else()
			message(STATUS "Atomics provided by libatomic - no")
			message(FATAL_ERROR "Compiler must support std::atomic!")
		endif()
	else()
		message(FATAL_ERROR "Compiler appears to require libatomic, but cannot find it.")
	endif()
endif()

# Check availability of features which depend on library versions.
# TODO Ideally use check_symbol_exists() instead, reduce boilerplate.
if(ENABLE_DECODE)
	cmake_push_check_state()
	set(CMAKE_REQUIRED_INCLUDES "${PKGDEPS_INCLUDE_DIRS}")
	set(CMAKE_REQUIRED_LIBRARIES "sigrokdecode")
	foreach (LPATH ${PKGDEPS_LIBRARY_DIRS})
		list(APPEND CMAKE_REQUIRED_LINK_OPTIONS "-L${LPATH}")
	endforeach ()
	check_c_source_compiles("
	#include <libsigrokdecode/libsigrokdecode.h>
	int main(int argc, char *argv[])
	{
		(void)argc;
		(void)argv;
		return srd_session_send_eof(NULL);
	}
	" HAVE_SRD_SESSION_SEND_EOF)
	check_c_source_compiles("
	#include <libsigrokdecode/libsigrokdecode.h>
	int main(int argc, char *argv[])
	{
		(void)argc;
		(void)argv;
		return SRD_OUTPUT_LOGIC;
	}
	" HAVE_SRD_OUTPUT_LOGIC)
	cmake_pop_check_state()
endif()

cmake_push_check_state()
set(CMAKE_REQUIRED_INCLUDES "${PKGDEPS_INCLUDE_DIRS}")
set(CMAKE_REQUIRED_FLAGS "-std=c++${CMAKE_CXX_STANDARD}")
check_cxx_source_compiles("
#include <libsigrokcxx/libsigrokcxx.hpp>
int main(int argc, char *argv[])
{
	(void)argc;
	(void)argv;
	std::shared_ptr<sigrok::Packet> (sigrok::Context::*f)(Glib::DateTime) =
		&sigrok::Context::create_header_packet;
	(void)f;
	return 0;
}
" HAVE_SR_HEADER_PACKET_DATETIME)
cmake_pop_check_state()

if(ENABLE_DSL)
	if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
		message(FATAL_ERROR "ENABLE_DSL is only supported on Linux: hiding "
			"the symbols of the DreamSourceLab library has not been done "
			"for other platforms.")
	endif()
	add_subdirectory(third_party/dsl)
endif()

# Only the DreamSourceLab backend may include its library's headers.
file(GLOB_RECURSE PV_DSL_CHECKED_SOURCES ${PROJECT_SOURCE_DIR}/pv/*.cpp
	${PROJECT_SOURCE_DIR}/pv/*.hpp ${PROJECT_SOURCE_DIR}/main.cpp)
foreach(PV_CHECKED_SOURCE ${PV_DSL_CHECKED_SOURCES})
	if(NOT PV_CHECKED_SOURCE MATCHES "/pv/backend/dsl/")
		file(STRINGS ${PV_CHECKED_SOURCE} PV_FORBIDDEN_INCLUDES
			REGEX "#include[ \t]*[<\"]libsigrok4DSL/")
		if(PV_FORBIDDEN_INCLUDES)
			message(FATAL_ERROR "${PV_CHECKED_SOURCE} includes a libsigrok4DSL "
				"header. Only pv/backend/dsl/ may do that.")
		endif()
	endif()
endforeach()

# Only the sigrok backend may include libsigrok headers.
file(GLOB_RECURSE PV_CHECKED_SOURCES ${PROJECT_SOURCE_DIR}/pv/*.cpp
	${PROJECT_SOURCE_DIR}/pv/*.hpp ${PROJECT_SOURCE_DIR}/main.cpp)
foreach(PV_CHECKED_SOURCE ${PV_CHECKED_SOURCES})
	if(NOT PV_CHECKED_SOURCE MATCHES "/pv/backend/sigrok/")
		file(STRINGS ${PV_CHECKED_SOURCE} PV_FORBIDDEN_INCLUDES
			REGEX "#include[ \t]*[<\"]libsigrok(cxx)?/")
		if(PV_FORBIDDEN_INCLUDES)
			message(FATAL_ERROR "${PV_CHECKED_SOURCE} includes a libsigrok "
				"header. Only pv/backend/sigrok/ may do that.")
		endif()
	endif()
endforeach()

#===============================================================================
#= System Introspection
#-------------------------------------------------------------------------------

memaccess_check_unaligned_le(HAVE_UNALIGNED_LITTLE_ENDIAN_ACCESS)

#===============================================================================
#= Config Header
#-------------------------------------------------------------------------------

set(PV_TITLE Risetime)
set(PV_VERSION_STRING "0.1.3")

if(GLIBMM_2_4_FOUND)
	set(PV_GLIBMM_VERSION ${PKGDEPS_glibmm-2.4_VERSION})
else()
	set(PV_GLIBMM_VERSION ${PKGDEPS_glibmm-2.68_VERSION})
endif()

include(GetGitRevisionDescription)

# Append the revision hash unless we are exactly on a tagged release.
git_describe(PV_TAG_VERSION_STRING --match "risetime-${PV_VERSION_STRING}" --exact-match)
if(NOT PV_TAG_VERSION_STRING)
	get_git_head_revision(PV_REVSPEC PV_HASH)
	if(PV_HASH)
		string(SUBSTRING "${PV_HASH}" 0 7 PV_SHORTHASH)
		set(PV_VERSION_STRING "${PV_VERSION_STRING}-git-${PV_SHORTHASH}")
	endif()

	# Non-tagged releases use the unstable manual
	set(PV_MANUAL_VERSION "unstable")
else()
	# Tagged releases use a fixed manual version
	set(PV_MANUAL_VERSION ${PV_VERSION_STRING})
endif()

if(PV_VERSION_STRING MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)(-[-0-9a-z]*)?$")
	set(PV_VERSION_MAJOR ${CMAKE_MATCH_1})
	set(PV_VERSION_MINOR ${CMAKE_MATCH_2})
	set(PV_VERSION_MICRO ${CMAKE_MATCH_3})
	set(PV_VERSION_SUFFIX ${CMAKE_MATCH_4})
endif()

message(STATUS "${PV_TITLE} version: ${PV_VERSION_STRING}")

# The version the program reports is worked out again at every build
# (buildversion.h): the configure step above does not run when files are
# edited, and runs late after a commit.
find_package(Git QUIET)
add_custom_target(risetime-build-version ALL
	COMMAND ${CMAKE_COMMAND}
		-DSOURCE_DIR=${PROJECT_SOURCE_DIR}
		-DBASE_VERSION=${PV_VERSION_STRING}
		-DGIT_EXECUTABLE=${GIT_EXECUTABLE}
		-DOUTPUT=${PROJECT_BINARY_DIR}/buildversion.h
		-P ${PROJECT_SOURCE_DIR}/CMake/buildversion.cmake
	BYPRODUCTS ${PROJECT_BINARY_DIR}/buildversion.h
	VERBATIM)

configure_file (
	${PROJECT_SOURCE_DIR}/config.h.in
	${PROJECT_BINARY_DIR}/config.h
)

#===============================================================================
#= Sources
#-------------------------------------------------------------------------------

set(pulseview_SOURCES
	main.cpp
	pv/application.cpp
	pv/devicemanager.cpp
	pv/globalsettings.cpp
	pv/logging.cpp
	pv/mainwindow.cpp
	pv/metadata_obj.cpp
	pv/session.cpp
	pv/storesession.cpp
	pv/util.cpp
	pv/binding/binding.cpp
	pv/binding/inputoutput.cpp
	pv/binding/device.cpp
	pv/data/analog.cpp
	pv/data/analogsegment.cpp
	pv/data/logic.cpp
	pv/data/analogmeasure.cpp
	pv/data/logicanalysis.cpp
	pv/data/protocoldetect.cpp
	pv/data/logicsegment.cpp
	pv/data/mathsignal.cpp
	pv/data/signalbase.cpp
	pv/data/signaldata.cpp
	pv/data/autoset.cpp
	pv/data/glitchfilter.cpp
	pv/extensions/extension.cpp
	pv/data/softtrigger.cpp
	pv/data/spectrum.cpp
	pv/data/terminaltext.cpp
	pv/data/segment.cpp
	pv/backend/config.cpp
	pv/backend/device.cpp
	pv/backend/trigger.cpp
	pv/backend/sigrok/backend.cpp
	pv/backend/sigrok/config.cpp
	pv/backend/sigrok/device.cpp
	pv/backend/sigrok/file.cpp
	pv/backend/sigrok/strutil.cpp
	pv/dialogs/connect.cpp
	pv/dialogs/inputoutputoptions.cpp
	pv/dialogs/settings.cpp
	pv/dialogs/calibration.cpp
	pv/dialogs/storeprogress.cpp
	pv/popups/deviceoptions.cpp
	pv/popups/channels.cpp
	pv/prop/bool.cpp
	pv/prop/double.cpp
	pv/prop/enum.cpp
	pv/prop/int.cpp
	pv/prop/property.cpp
	pv/prop/string.cpp
	pv/analysissetup.cpp
	pv/subwindows/subwindowbase.cpp
	pv/subwindows/measure/subwindow.cpp
	pv/subwindows/search/subwindow.cpp
	pv/subwindows/trigger/subwindow.cpp
	pv/toolbars/mainbar.cpp
	pv/views/trace/analogsignal.cpp
	pv/views/trace/cursor.cpp
	pv/views/trace/cursorpair.cpp
	pv/views/trace/flag.cpp
	pv/views/trace/header.cpp
	pv/views/trace/mathsignal.cpp
	pv/views/trace/marginwidget.cpp
	pv/views/trace/logicsignal.cpp
	pv/views/trace/ruler.cpp
	pv/views/trace/signal.cpp
	pv/views/trace/timeitem.cpp
	pv/views/trace/timemarker.cpp
	pv/views/trace/trace.cpp
	pv/views/trace/tracegroup.cpp
	pv/views/trace/tracepalette.cpp
	pv/views/trace/tracetreeitem.cpp
	pv/views/trace/tracetreeitemowner.cpp
	pv/views/trace/triggermarker.cpp
	pv/views/trace/view.cpp
	pv/views/trace/viewitem.cpp
	pv/views/trace/viewitemowner.cpp
	pv/views/trace/viewitempaintparams.cpp
	pv/views/trace/viewport.cpp
	pv/views/trace/viewwidget.cpp
	pv/views/viewbase.cpp
	pv/views/analysis/plotwidget.cpp
	pv/views/spectrum/view.cpp
	pv/views/xy/view.cpp
	pv/views/trace/standardbar.cpp
	pv/widgets/colorbutton.cpp
	pv/widgets/colorpopup.cpp
	pv/widgets/devicetoolbutton.cpp
	pv/widgets/exportmenu.cpp
	pv/widgets/flowlayout.cpp
	pv/widgets/importmenu.cpp
	pv/widgets/configeditor.cpp
	pv/widgets/popup.cpp
	pv/widgets/popuptoolbutton.cpp
	pv/widgets/sweeptimingwidget.cpp
	pv/widgets/timestampspinbox.cpp
	pv/widgets/wellarray.cpp
)

# This list includes only QObject derived class headers.
set(pulseview_HEADERS
	pv/exprtk.hpp
	pv/logging.hpp
	pv/globalsettings.hpp
	pv/mainwindow.hpp
	pv/metadata_obj.hpp
	pv/session.hpp
	pv/storesession.hpp
	pv/binding/device.hpp
	pv/data/analog.hpp
	pv/data/analogsegment.hpp
	pv/data/logic.hpp
	pv/data/logicsegment.hpp
	pv/data/mathsignal.hpp
	pv/data/signalbase.hpp
	pv/dialogs/connect.hpp
	pv/dialogs/inputoutputoptions.hpp
	pv/dialogs/settings.hpp
	pv/dialogs/calibration.hpp
	pv/dialogs/storeprogress.hpp
	pv/popups/channels.hpp
	pv/popups/deviceoptions.hpp
	pv/prop/bool.hpp
	pv/prop/double.hpp
	pv/prop/enum.hpp
	pv/prop/int.hpp
	pv/prop/property.hpp
	pv/prop/string.hpp
	pv/subwindows/subwindowbase.hpp
	pv/subwindows/measure/subwindow.hpp
	pv/subwindows/search/subwindow.hpp
	pv/subwindows/trigger/subwindow.hpp
	pv/toolbars/mainbar.hpp
	pv/views/trace/analogsignal.hpp
	pv/views/trace/cursor.hpp
	pv/views/trace/flag.hpp
	pv/views/trace/header.hpp
	pv/views/trace/logicsignal.hpp
	pv/views/trace/mathsignal.hpp
	pv/views/trace/marginwidget.hpp
	pv/views/trace/ruler.hpp
	pv/views/trace/signal.hpp
	pv/views/trace/timeitem.hpp
	pv/views/trace/timemarker.hpp
	pv/views/trace/trace.hpp
	pv/views/trace/tracegroup.hpp
	pv/views/trace/tracetreeitem.hpp
	pv/views/trace/triggermarker.hpp
	pv/views/trace/view.hpp
	pv/views/trace/viewitem.hpp
	pv/views/trace/viewport.hpp
	pv/views/trace/viewwidget.hpp
	pv/views/viewbase.hpp
	pv/views/analysis/plotwidget.hpp
	pv/views/spectrum/view.hpp
	pv/views/xy/view.hpp
	pv/views/trace/standardbar.hpp
	pv/widgets/colorbutton.hpp
	pv/widgets/colorpopup.hpp
	pv/widgets/devicetoolbutton.hpp
	pv/widgets/exportmenu.hpp
	pv/widgets/flowlayout.hpp
	pv/widgets/importmenu.hpp
	pv/widgets/popup.hpp
	pv/widgets/popuptoolbutton.hpp
	pv/widgets/sweeptimingwidget.hpp
	pv/widgets/timestampspinbox.hpp
	pv/widgets/wellarray.hpp
)

set(pulseview_RESOURCES
	risetime.qrc
)

if(ENABLE_SIGNALS)
	list(APPEND pulseview_SOURCES signalhandler.cpp)
	list(APPEND pulseview_HEADERS signalhandler.hpp)
endif()

if(ENABLE_AUTOMATION)
	list(APPEND pulseview_SOURCES
		pv/automation/commands.cpp
		pv/automation/requesthandler.cpp
		pv/automation/server.cpp
		pv/automation/tokenstore.cpp
		pv/automation/usbcheck.cpp
		pv/dialogs/automationtoken.cpp
	)
	list(APPEND pulseview_HEADERS
		pv/automation/commands.hpp
		pv/automation/server.hpp
		pv/automation/tokenstore.hpp
		pv/dialogs/automationtoken.hpp
	)
	list(APPEND pulseview_RESOURCES automation.qrc)
endif()

if(ENABLE_DSL)
	list(APPEND pulseview_SOURCES
		pv/backend/dsl/backend.cpp
		pv/backend/dsl/convert.cpp
		pv/backend/dsl/device.cpp
	)
endif()

if(ENABLE_DECODE)
	list(APPEND pulseview_SOURCES
		pv/binding/decoder.cpp
		pv/data/decodesignal.cpp
		pv/extensions/measurementhost.cpp
		pv/data/decode/annotation.cpp
		pv/data/decode/valueformat.cpp
		pv/data/decode/decoder.cpp
		pv/data/decode/row.cpp
		pv/data/decode/rowdata.cpp
		pv/subwindows/decoder_selector/item.cpp
		pv/subwindows/decoder_selector/model.cpp
		pv/subwindows/decoder_selector/subwindow.cpp
		pv/views/decoder_binary/view.cpp
		pv/views/terminal/view.cpp
		pv/views/decoder_binary/QHexView.cpp
		pv/views/tabular_decoder/model.cpp
		pv/views/tabular_decoder/view.cpp
		pv/views/trace/decodetrace.cpp
		pv/widgets/decodergroupbox.cpp
		pv/widgets/decodermenu.cpp
	)

	list(APPEND pulseview_HEADERS
		pv/data/decodesignal.hpp
		pv/subwindows/decoder_selector/subwindow.hpp
		pv/views/decoder_binary/view.hpp
		pv/views/terminal/view.hpp
		pv/views/decoder_binary/QHexView.hpp
		pv/views/tabular_decoder/view.hpp
		pv/views/trace/decodetrace.hpp
		pv/widgets/decodergroupbox.hpp
		pv/widgets/decodermenu.hpp
	)
endif()

if(WIN32)
	# Use the sigrok icon for the risetime.exe executable.
	set(CMAKE_RC_COMPILE_OBJECT "${CMAKE_RC_COMPILER} -O coff -I${CMAKE_CURRENT_SOURCE_DIR} <SOURCE> <OBJECT>")
	enable_language(RC)
	list(APPEND pulseview_SOURCES risetimeico.rc)
endif()

if(ANDROID)
	list(APPEND pulseview_SOURCES
		android/assetreader.cpp
		android/loghandler.cpp
	)
endif()

if(Qt5_FOUND)
	qt5_add_resources(pulseview_RESOURCES_RCC ${pulseview_RESOURCES})
else()
	qt6_add_resources(pulseview_RESOURCES_RCC ${pulseview_RESOURCES})
endif()

#===============================================================================
#= Translations
#-------------------------------------------------------------------------------

file(GLOB TS_FILES ${CMAKE_SOURCE_DIR}/l10n/*.ts)
set_property(SOURCE ${TS_FILES} PROPERTY OUTPUT_LOCATION ${CMAKE_BINARY_DIR}/l10n)
if (NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
	configure_file("translations.qrc" "translations.qrc" COPYONLY)
endif ()

if(Qt5_FOUND)
	qt5_add_translation(QM_FILES ${TS_FILES})
	qt5_add_resources(pulseview_RESOURCES_RCC ${CMAKE_BINARY_DIR}/translations.qrc)
	if (ENABLE_TS_UPDATE)
		qt5_create_translation(QM_FILES ${pulseview_SOURCES} ${TS_FILES})
	endif ()
else()
	qt6_add_translation(QM_FILES ${TS_FILES})
	qt6_add_resources(pulseview_RESOURCES_RCC ${CMAKE_BINARY_DIR}/translations.qrc)
	if (ENABLE_TS_UPDATE)
		qt6_create_translation(QM_FILES ${pulseview_SOURCES} ${TS_FILES})
	endif ()
endif()

#===============================================================================
#= Global Definitions
#-------------------------------------------------------------------------------

add_definitions(-DQT_NO_KEYWORDS)
add_definitions(-D__STDC_LIMIT_MACROS)
add_definitions(-Wall -Wextra)
add_definitions(${REQUIRED_STD_CXX_FLAGS})

add_definitions(-DBOOST_MATH_DISABLE_FLOAT128=1)
if(WIN32)
	add_definitions(-Wa,-mbig-obj -O3)
endif()

if(ENABLE_FLOW)
	add_definitions(-DENABLE_FLOW)
endif()

if(ENABLE_DECODE)
	add_definitions(-DENABLE_DECODE)
endif()

if(ENABLE_DSL)
	add_definitions(-DENABLE_DSL)
endif()

if(ENABLE_AUTOMATION)
	add_definitions(-DENABLE_AUTOMATION)
endif()

if(NOT DISABLE_WERROR)
	add_definitions(-Werror)
endif()

if(ENABLE_SIGNALS)
	add_definitions(-DENABLE_SIGNALS)
endif()

if(ENABLE_STACKTRACE)
	add_definitions(-DENABLE_STACKTRACE -no-pie -fno-pie)
	if (Backtrace_FOUND)
		add_definitions(-DBOOST_STACKTRACE_USE_BACKTRACE)
	endif()
endif()

#===============================================================================
#= Global Include Directories
#-------------------------------------------------------------------------------

include_directories(
	${CMAKE_CURRENT_BINARY_DIR}
	${CMAKE_CURRENT_SOURCE_DIR}
	${Boost_INCLUDE_DIRS}
)

if(STATIC_PKGDEPS_LIBS)
	include_directories(${PKGDEPS_STATIC_INCLUDE_DIRS})
else()
	include_directories(${PKGDEPS_INCLUDE_DIRS})
endif()

#===============================================================================
#= Linker Configuration
#-------------------------------------------------------------------------------

link_directories(${Boost_LIBRARY_DIRS})

set(PULSEVIEW_LINK_LIBS
	${Boost_LIBRARIES}
	${QT_LIBRARIES}
	${CMAKE_THREAD_LIBS_INIT}
	${LIBATOMIC_LIBRARY}
)

if(STATIC_PKGDEPS_LIBS)
	link_directories(${PKGDEPS_STATIC_LIBRARY_DIRS})
	list(APPEND PULSEVIEW_LINK_LIBS ${PKGDEPS_STATIC_LDFLAGS})
else()
	link_directories(${PKGDEPS_LIBRARY_DIRS})
	list(APPEND PULSEVIEW_LINK_LIBS ${PKGDEPS_LIBRARIES})
endif()

if(WIN32)
	# On Windows we need to statically link the libqsvg imageformat
	# plugin (and the QtSvg component) for SVG graphics/icons to work.
	# We also need QWindowsIntegrationPlugin, Qt5PlatformSupport (only for
	# Qt < 5.8.0), and all Qt libs and their dependencies.
	add_definitions(-DQT_STATICPLUGIN)
	if(Qt5_FOUND)
		list(APPEND PULSEVIEW_LINK_LIBS Qt5::QSvgPlugin)
		list(APPEND PULSEVIEW_LINK_LIBS Qt5::QWindowsIntegrationPlugin)
		if(Qt5Gui_VERSION VERSION_LESS 5.8.0)
			list(APPEND PULSEVIEW_LINK_LIBS -lQt5PlatformSupport)
		endif()
		list(APPEND PULSEVIEW_LINK_LIBS ${QT5ALL_LDFLAGS})
	else()
		list(APPEND PULSEVIEW_LINK_LIBS Qt6::QSvgPlugin)
		list(APPEND PULSEVIEW_LINK_LIBS Qt6::QWindowsIntegrationPlugin)
		list(APPEND PULSEVIEW_LINK_LIBS ${QT6ALL_LDFLAGS})
	endif()
endif()

if(ENABLE_DSL)
	list(APPEND PULSEVIEW_LINK_LIBS risetime-dsl)
endif()

if(ENABLE_STACKTRACE)
	list(APPEND PULSEVIEW_LINK_LIBS ${CMAKE_DL_LIBS} ${Backtrace_LIBRARIES})
	link_libraries("-no-pie -fno-pie")
endif()

if(ANDROID)
	list(APPEND PULSEVIEW_LINK_LIBS "-llog")
endif()

set(INPUT_FILES_LIST ${pulseview_SOURCES} ${pulseview_RESOURCES_RCC} ${QM_FILES})
if(ANDROID)
	add_library(${PROJECT_NAME} SHARED ${INPUT_FILES_LIST})
else()
	add_executable(${PROJECT_NAME} ${INPUT_FILES_LIST})
endif()

target_link_libraries(${PROJECT_NAME} ${PULSEVIEW_LINK_LIBS})
add_dependencies(${PROJECT_NAME} risetime-build-version)

# Runs from a build tree find Risetime's own decoders in the source tree;
# an installed program has share/risetime/decoders, which comes first.
set_property(SOURCE main.cpp APPEND PROPERTY COMPILE_DEFINITIONS
	"RISETIME_SOURCE_DECODER_DIR=\"${PROJECT_SOURCE_DIR}/decoders\"")

if(WIN32 AND NOT ${CMAKE_BUILD_TYPE} STREQUAL "Debug")
	# Pass -mwindows so that no "DOS box" opens when Risetime is started.
	set_target_properties(${PROJECT_NAME} PROPERTIES LINK_FLAGS "-mwindows")
endif()

#===============================================================================
#= Installation
#-------------------------------------------------------------------------------

# Install the executable.
install(TARGETS ${PROJECT_NAME} DESTINATION bin/)

if(ENABLE_DECODE)
	install(DIRECTORY decoders/
		DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/risetime/decoders
		PATTERN "__pycache__" EXCLUDE)
	# The decoders' helper package, next to them but outside the folder
	# that libsigrokdecode loads decoders from.
	install(DIRECTORY decoder-lib/
		DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/risetime/decoder-lib
		PATTERN "__pycache__" EXCLUDE)
endif()

install(DIRECTORY examples/
	DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/risetime/examples)

install(DIRECTORY extensions/
	DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/risetime/extensions
	PATTERN "__pycache__" EXCLUDE)

if(ENABLE_DSL)
	set_target_properties(${PROJECT_NAME} PROPERTIES
		INSTALL_RPATH "\$ORIGIN/../${CMAKE_INSTALL_LIBDIR}/risetime")
	install(FILES contrib/60-risetime-dreamsourcelab.rules
		DESTINATION lib/udev/rules.d)
	if(DSL_FIRMWARE_DIR)
		install(DIRECTORY ${DSL_FIRMWARE_DIR}/
			DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/risetime/dsl-firmware
			FILES_MATCHING PATTERN "*.fw" PATTERN "*.bin")
	endif()
endif()

# Install the manpage.
install(FILES doc/risetime.1 DESTINATION ${CMAKE_INSTALL_MANDIR}/man1 COMPONENT doc)

# Install the desktop file.
# The automation server without a window, as a systemd user service (not
# enabled by installing it).
if(ENABLE_AUTOMATION AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
	configure_file(contrib/risetime-automation.service.in
		${CMAKE_CURRENT_BINARY_DIR}/risetime-automation.service @ONLY)
	install(FILES ${CMAKE_CURRENT_BINARY_DIR}/risetime-automation.service
		DESTINATION ${CMAKE_INSTALL_PREFIX}/lib/systemd/user)
	# The Claude Code plugin, which is also its own marketplace:
	# claude plugin marketplace add <datadir>/risetime/claude-code
	install(DIRECTORY contrib/claude-code/
		DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/risetime/claude-code)
endif()

install(FILES contrib/org.risetime.Risetime.desktop DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/applications)

# Install the AppData/AppStream file.
install(FILES contrib/org.risetime.Risetime.appdata.xml DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/metainfo)

# Install the Risetime icons.
install(FILES icons/risetime.png DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/48x48/apps)
install(FILES icons/risetime.svg DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/scalable/apps)

# Generate Windows installer script.
configure_file(contrib/risetime_cross.nsi.in ${CMAKE_CURRENT_BINARY_DIR}/contrib/risetime_cross.nsi @ONLY)

#===============================================================================
#= Packaging (handled by CPack)
#-------------------------------------------------------------------------------

set(CPACK_PACKAGE_VERSION_MAJOR ${PV_VERSION_MAJOR})
set(CPACK_PACKAGE_VERSION_MINOR ${PV_VERSION_MINOR})
set(CPACK_PACKAGE_VERSION_PATCH ${PV_VERSION_MICRO})
set(CPACK_PACKAGE_DESCRIPTION_FILE ${CMAKE_CURRENT_SOURCE_DIR}/README.md)
set(CPACK_RESOURCE_FILE_LICENSE ${CMAKE_CURRENT_SOURCE_DIR}/COPYING)
set(CPACK_SOURCE_IGNORE_FILES ${CMAKE_CURRENT_BINARY_DIR} ".gitignore" ".git")
set(CPACK_SOURCE_PACKAGE_FILE_NAME "${CMAKE_PROJECT_NAME}-${PV_VERSION_STRING}")
set(CPACK_SOURCE_GENERATOR "TGZ")
set(CPACK_PACKAGE_NAME "risetime")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Logic analyzer and oscilloscope software")
set(CPACK_PACKAGE_CONTACT "Risetime developers")
set(CPACK_DEBIAN_PACKAGE_SECTION "electronics")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "libsigrokcxx4t64 | libsigrokcxx4, libsigrokdecode4, libglibmm-2.4-1t64 | libglibmm-2.4-1v5, libzip4t64 | libzip4, libqt6svg6, libboost-filesystem1.83.0, libboost-serialization1.83.0")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "sigrok-firmware-fx2lafw")
if(ENABLE_AUTOMATION)
	set(CPACK_DEBIAN_PACKAGE_DEPENDS "${CPACK_DEBIAN_PACKAGE_DEPENDS}, libqt6httpserver6")
endif()
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)

include(CPack)

#===============================================================================
#= Tests
#-------------------------------------------------------------------------------

if(ENABLE_TESTS)
	add_subdirectory(test)
	enable_testing()
	add_test(test ${CMAKE_CURRENT_BINARY_DIR}/test/risetime-test)
endif()
