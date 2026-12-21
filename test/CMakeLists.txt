##
## This file is part of the PulseView project.
##
## Copyright (C) 2012 Joel Holdsworth <joel@airwebreathe.org.uk>
## Copyright (C) 2012 Alexandru Gagniuc <mr.nuke.me@gmail.com>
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

set(pulseview_TEST_SOURCES
	${PROJECT_SOURCE_DIR}/pv/application.cpp
	${PROJECT_SOURCE_DIR}/pv/devicemanager.cpp
	${PROJECT_SOURCE_DIR}/pv/globalsettings.cpp
	${PROJECT_SOURCE_DIR}/pv/logging.cpp
	${PROJECT_SOURCE_DIR}/pv/mainwindow.cpp
	${PROJECT_SOURCE_DIR}/pv/metadata_obj.cpp
	${PROJECT_SOURCE_DIR}/pv/session.cpp
	${PROJECT_SOURCE_DIR}/pv/storesession.cpp
	${PROJECT_SOURCE_DIR}/pv/util.cpp
	${PROJECT_SOURCE_DIR}/pv/binding/binding.cpp
	${PROJECT_SOURCE_DIR}/pv/binding/device.cpp
	${PROJECT_SOURCE_DIR}/pv/binding/inputoutput.cpp
	${PROJECT_SOURCE_DIR}/pv/data/analog.cpp
	${PROJECT_SOURCE_DIR}/pv/data/analogsegment.cpp
	${PROJECT_SOURCE_DIR}/pv/data/logic.cpp
	${PROJECT_SOURCE_DIR}/pv/data/analogmeasure.cpp
	${PROJECT_SOURCE_DIR}/pv/data/logicanalysis.cpp
	${PROJECT_SOURCE_DIR}/pv/data/protocoldetect.cpp
	${PROJECT_SOURCE_DIR}/pv/data/logicsegment.cpp
	${PROJECT_SOURCE_DIR}/pv/data/mathsignal.cpp
	${PROJECT_SOURCE_DIR}/pv/data/segment.cpp
	${PROJECT_SOURCE_DIR}/pv/data/signalbase.cpp
	${PROJECT_SOURCE_DIR}/pv/data/signaldata.cpp
	${PROJECT_SOURCE_DIR}/pv/data/autoset.cpp
	${PROJECT_SOURCE_DIR}/pv/data/glitchfilter.cpp
	${PROJECT_SOURCE_DIR}/pv/extensions/extension.cpp
	${PROJECT_SOURCE_DIR}/pv/data/softtrigger.cpp
	${PROJECT_SOURCE_DIR}/pv/data/spectrum.cpp
	${PROJECT_SOURCE_DIR}/pv/data/terminaltext.cpp
	${PROJECT_SOURCE_DIR}/pv/backend/config.cpp
	${PROJECT_SOURCE_DIR}/pv/backend/device.cpp
	${PROJECT_SOURCE_DIR}/pv/backend/trigger.cpp
	${PROJECT_SOURCE_DIR}/pv/backend/sigrok/backend.cpp
	${PROJECT_SOURCE_DIR}/pv/backend/sigrok/config.cpp
	${PROJECT_SOURCE_DIR}/pv/backend/sigrok/device.cpp
	${PROJECT_SOURCE_DIR}/pv/backend/sigrok/file.cpp
	${PROJECT_SOURCE_DIR}/pv/backend/sigrok/strutil.cpp
	${PROJECT_SOURCE_DIR}/pv/dialogs/connect.cpp
	${PROJECT_SOURCE_DIR}/pv/dialogs/inputoutputoptions.cpp
	${PROJECT_SOURCE_DIR}/pv/dialogs/settings.cpp
	${PROJECT_SOURCE_DIR}/pv/dialogs/calibration.cpp
	${PROJECT_SOURCE_DIR}/pv/dialogs/storeprogress.cpp
	${PROJECT_SOURCE_DIR}/pv/prop/bool.cpp
	${PROJECT_SOURCE_DIR}/pv/prop/double.cpp
	${PROJECT_SOURCE_DIR}/pv/prop/enum.cpp
	${PROJECT_SOURCE_DIR}/pv/prop/int.cpp
	${PROJECT_SOURCE_DIR}/pv/prop/property.cpp
	${PROJECT_SOURCE_DIR}/pv/prop/string.cpp
	${PROJECT_SOURCE_DIR}/pv/popups/channels.cpp
	${PROJECT_SOURCE_DIR}/pv/popups/deviceoptions.cpp
	${PROJECT_SOURCE_DIR}/pv/analysissetup.cpp
	${PROJECT_SOURCE_DIR}/pv/subwindows/subwindowbase.cpp
	${PROJECT_SOURCE_DIR}/pv/subwindows/measure/subwindow.cpp
	${PROJECT_SOURCE_DIR}/pv/subwindows/search/subwindow.cpp
	${PROJECT_SOURCE_DIR}/pv/subwindows/trigger/subwindow.cpp
	${PROJECT_SOURCE_DIR}/pv/toolbars/mainbar.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/analogsignal.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/cursor.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/cursorpair.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/flag.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/header.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/mathsignal.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/marginwidget.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/logicsignal.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/ruler.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/signal.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/timeitem.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/timemarker.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/trace.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/tracegroup.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/tracepalette.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/tracetreeitem.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/tracetreeitemowner.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/triggermarker.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/view.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/viewitem.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/viewitemowner.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/viewitempaintparams.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/viewport.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/viewwidget.cpp
	${PROJECT_SOURCE_DIR}/pv/views/viewbase.cpp
	${PROJECT_SOURCE_DIR}/pv/views/analysis/plotwidget.cpp
	${PROJECT_SOURCE_DIR}/pv/views/spectrum/view.cpp
	${PROJECT_SOURCE_DIR}/pv/views/xy/view.cpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/standardbar.cpp
	${PROJECT_SOURCE_DIR}/pv/widgets/colorbutton.cpp
	${PROJECT_SOURCE_DIR}/pv/widgets/colorpopup.cpp
	${PROJECT_SOURCE_DIR}/pv/widgets/devicetoolbutton.cpp
	${PROJECT_SOURCE_DIR}/pv/widgets/exportmenu.cpp
	${PROJECT_SOURCE_DIR}/pv/widgets/flowlayout.cpp
	${PROJECT_SOURCE_DIR}/pv/widgets/importmenu.cpp
	${PROJECT_SOURCE_DIR}/pv/widgets/configeditor.cpp
	${PROJECT_SOURCE_DIR}/pv/widgets/popup.cpp
	${PROJECT_SOURCE_DIR}/pv/widgets/popuptoolbutton.cpp
	${PROJECT_SOURCE_DIR}/pv/widgets/sweeptimingwidget.cpp
	${PROJECT_SOURCE_DIR}/pv/widgets/timestampspinbox.cpp
	${PROJECT_SOURCE_DIR}/pv/widgets/wellarray.cpp
	data/analogsegment.cpp
	data/logicsegment.cpp
	analysispanels.cpp
	backend/acquisition.cpp
	backend/backend.cpp
	backend/fakebackend.cpp
	data/analogmeasure.cpp
	data/boundedsegment.cpp
	data/logicanalysis.cpp
	data/protocoldetect.cpp
	data/segment.cpp
	data/softcapture.cpp
	extensions.cpp
	data/spectrum.cpp
	view/ruler.cpp
	test.cpp
	util.cpp
)

# This list includes only QObject derived class headers.
set(pulseview_TEST_HEADERS
	${PROJECT_SOURCE_DIR}/pv/application.hpp
	${PROJECT_SOURCE_DIR}/pv/devicemanager.hpp
	${PROJECT_SOURCE_DIR}/pv/exprtk.hpp
	${PROJECT_SOURCE_DIR}/pv/globalsettings.hpp
	${PROJECT_SOURCE_DIR}/pv/logging.hpp
	${PROJECT_SOURCE_DIR}/pv/mainwindow.hpp
	${PROJECT_SOURCE_DIR}/pv/metadata_obj.hpp
	${PROJECT_SOURCE_DIR}/pv/session.hpp
	${PROJECT_SOURCE_DIR}/pv/storesession.hpp
	${PROJECT_SOURCE_DIR}/pv/binding/device.hpp
	${PROJECT_SOURCE_DIR}/pv/data/analog.hpp
	${PROJECT_SOURCE_DIR}/pv/data/analogsegment.hpp
	${PROJECT_SOURCE_DIR}/pv/data/logic.hpp
	${PROJECT_SOURCE_DIR}/pv/data/logicsegment.hpp
	${PROJECT_SOURCE_DIR}/pv/data/mathsignal.hpp
	${PROJECT_SOURCE_DIR}/pv/data/signalbase.hpp
	${PROJECT_SOURCE_DIR}/pv/dialogs/connect.hpp
	${PROJECT_SOURCE_DIR}/pv/dialogs/inputoutputoptions.hpp
	${PROJECT_SOURCE_DIR}/pv/dialogs/settings.hpp
	${PROJECT_SOURCE_DIR}/pv/dialogs/calibration.hpp
	${PROJECT_SOURCE_DIR}/pv/dialogs/storeprogress.hpp
	${PROJECT_SOURCE_DIR}/pv/popups/channels.hpp
	${PROJECT_SOURCE_DIR}/pv/popups/deviceoptions.hpp
	${PROJECT_SOURCE_DIR}/pv/prop/bool.hpp
	${PROJECT_SOURCE_DIR}/pv/prop/double.hpp
	${PROJECT_SOURCE_DIR}/pv/prop/enum.hpp
	${PROJECT_SOURCE_DIR}/pv/prop/int.hpp
	${PROJECT_SOURCE_DIR}/pv/prop/property.hpp
	${PROJECT_SOURCE_DIR}/pv/prop/string.hpp
	${PROJECT_SOURCE_DIR}/pv/subwindows/subwindowbase.hpp
	${PROJECT_SOURCE_DIR}/pv/subwindows/measure/subwindow.hpp
	${PROJECT_SOURCE_DIR}/pv/subwindows/search/subwindow.hpp
	${PROJECT_SOURCE_DIR}/pv/subwindows/trigger/subwindow.hpp
	${PROJECT_SOURCE_DIR}/pv/toolbars/mainbar.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/analogsignal.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/cursor.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/flag.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/header.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/logicsignal.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/mathsignal.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/marginwidget.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/ruler.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/signal.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/timeitem.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/timemarker.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/trace.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/tracegroup.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/tracetreeitem.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/triggermarker.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/view.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/viewitem.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/viewport.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/viewwidget.hpp
	${PROJECT_SOURCE_DIR}/pv/views/viewbase.hpp
	${PROJECT_SOURCE_DIR}/pv/views/analysis/plotwidget.hpp
	${PROJECT_SOURCE_DIR}/pv/views/spectrum/view.hpp
	${PROJECT_SOURCE_DIR}/pv/views/xy/view.hpp
	${PROJECT_SOURCE_DIR}/pv/views/trace/standardbar.hpp
	${PROJECT_SOURCE_DIR}/pv/widgets/colorbutton.hpp
	${PROJECT_SOURCE_DIR}/pv/widgets/colorpopup.hpp
	${PROJECT_SOURCE_DIR}/pv/widgets/devicetoolbutton.hpp
	${PROJECT_SOURCE_DIR}/pv/widgets/exportmenu.hpp
	${PROJECT_SOURCE_DIR}/pv/widgets/flowlayout.hpp
	${PROJECT_SOURCE_DIR}/pv/widgets/importmenu.hpp
	${PROJECT_SOURCE_DIR}/pv/widgets/popup.hpp
	${PROJECT_SOURCE_DIR}/pv/widgets/popuptoolbutton.hpp
	${PROJECT_SOURCE_DIR}/pv/widgets/sweeptimingwidget.hpp
	${PROJECT_SOURCE_DIR}/pv/widgets/timestampspinbox.hpp
	${PROJECT_SOURCE_DIR}/pv/widgets/wellarray.hpp
)

if(ENABLE_AUTOMATION)
	list(APPEND pulseview_TEST_SOURCES
		${PROJECT_SOURCE_DIR}/pv/automation/commands.cpp
		${PROJECT_SOURCE_DIR}/pv/automation/requesthandler.cpp
		${PROJECT_SOURCE_DIR}/pv/automation/server.cpp
		${PROJECT_SOURCE_DIR}/pv/automation/tokenstore.cpp
		${PROJECT_SOURCE_DIR}/pv/automation/usbcheck.cpp
		${PROJECT_SOURCE_DIR}/pv/dialogs/automationtoken.cpp
		automation.cpp
	)
	list(APPEND pulseview_TEST_HEADERS
		${PROJECT_SOURCE_DIR}/pv/automation/commands.hpp
		${PROJECT_SOURCE_DIR}/pv/automation/server.hpp
		${PROJECT_SOURCE_DIR}/pv/automation/tokenstore.hpp
		${PROJECT_SOURCE_DIR}/pv/dialogs/automationtoken.hpp
	)
	qt6_add_resources(pulseview_TEST_RESOURCES_RCC
		${PROJECT_SOURCE_DIR}/automation.qrc)
	list(APPEND pulseview_TEST_SOURCES ${pulseview_TEST_RESOURCES_RCC})
endif()

if(ENABLE_DSL)
	list(APPEND pulseview_TEST_SOURCES
		${PROJECT_SOURCE_DIR}/pv/backend/dsl/backend.cpp
		${PROJECT_SOURCE_DIR}/pv/backend/dsl/convert.cpp
		${PROJECT_SOURCE_DIR}/pv/backend/dsl/device.cpp
		backend/dsl.cpp
	)
endif()

if(ENABLE_DECODE)
	list(APPEND pulseview_TEST_SOURCES
		${PROJECT_SOURCE_DIR}/pv/binding/decoder.cpp
		${PROJECT_SOURCE_DIR}/pv/data/decodesignal.cpp
		${PROJECT_SOURCE_DIR}/pv/extensions/measurementhost.cpp
		${PROJECT_SOURCE_DIR}/pv/data/decode/annotation.cpp
		${PROJECT_SOURCE_DIR}/pv/data/decode/valueformat.cpp
		${PROJECT_SOURCE_DIR}/pv/data/decode/decoder.cpp
		${PROJECT_SOURCE_DIR}/pv/data/decode/row.cpp
		${PROJECT_SOURCE_DIR}/pv/data/decode/rowdata.cpp
		${PROJECT_SOURCE_DIR}/pv/subwindows/decoder_selector/item.cpp
		${PROJECT_SOURCE_DIR}/pv/subwindows/decoder_selector/model.cpp
		${PROJECT_SOURCE_DIR}/pv/subwindows/decoder_selector/subwindow.cpp
		decode.cpp
		${PROJECT_SOURCE_DIR}/pv/views/decoder_binary/view.cpp
		${PROJECT_SOURCE_DIR}/pv/views/terminal/view.cpp
		${PROJECT_SOURCE_DIR}/pv/views/decoder_binary/QHexView.cpp
		${PROJECT_SOURCE_DIR}/pv/views/tabular_decoder/model.cpp
		${PROJECT_SOURCE_DIR}/pv/views/tabular_decoder/view.cpp
		${PROJECT_SOURCE_DIR}/pv/views/trace/decodetrace.cpp
		${PROJECT_SOURCE_DIR}/pv/widgets/decodergroupbox.cpp
		${PROJECT_SOURCE_DIR}/pv/widgets/decodermenu.cpp
	)

	list(APPEND pulseview_TEST_HEADERS
		${PROJECT_SOURCE_DIR}/pv/data/decodesignal.hpp
		${PROJECT_SOURCE_DIR}/pv/subwindows/decoder_selector/subwindow.hpp
		${PROJECT_SOURCE_DIR}/pv/views/decoder_binary/view.hpp
		${PROJECT_SOURCE_DIR}/pv/views/terminal/view.hpp
		${PROJECT_SOURCE_DIR}/pv/views/decoder_binary/QHexView.hpp
		${PROJECT_SOURCE_DIR}/pv/views/tabular_decoder/view.hpp
		${PROJECT_SOURCE_DIR}/pv/views/trace/decodetrace.hpp
		${PROJECT_SOURCE_DIR}/pv/widgets/decodergroupbox.hpp
		${PROJECT_SOURCE_DIR}/pv/widgets/decodermenu.hpp
	)
endif()

# On MinGW we need to use static linking.
if(NOT WIN32)
	add_definitions(-DBOOST_TEST_DYN_LINK)
endif()

add_definitions(-DTEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
add_definitions(-DTEST_DECODER_DIR="${PROJECT_SOURCE_DIR}/decoders")
add_definitions(-DTEST_EXTENSION_DIR="${PROJECT_SOURCE_DIR}/extensions")
add_definitions(-DTEST_EXAMPLE_DIR="${PROJECT_SOURCE_DIR}/examples")
add_definitions(-DTEST_SKILL_DIR="${PROJECT_SOURCE_DIR}/contrib/claude-code/skills")

add_executable(risetime-test
	${pulseview_TEST_SOURCES}
	${pulseview_TEST_HEADERS_MOC}
)

target_link_libraries(risetime-test ${PULSEVIEW_LINK_LIBS})
add_dependencies(risetime-test risetime-build-version)

