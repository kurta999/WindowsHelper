cmake_minimum_required(VERSION 3.21)

if(POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif()

project(WindowsHelper VERSION 1.7 LANGUAGES C CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

option(WINDOWSHELPER_BUILD_APP "Build the WindowsHelper desktop application" ON)
option(WINDOWSHELPER_USE_HIDAPI "Enable HIDAPI support" ON)
option(WINDOWSHELPER_USE_OPENCV "Enable OpenCV-based image recognition" OFF)
option(WINDOWSHELPER_USE_BSEC "Enable an externally supplied Bosch BSEC library (64-bit Windows only)" OFF)
option(WINDOWSHELPER_BUILD_EXTERNAL_TESTS "Build tests that require SQLite and Boost" ${WINDOWSHELPER_BUILD_APP})
option(WINDOWSHELPER_BUILD_FUZZERS "Build libFuzzer targets for network and protocol parsers" OFF)
option(WINDOWSHELPER_WARNINGS_AS_ERRORS "Treat warnings from WindowsHelper code as errors" OFF)
option(WINDOWSHELPER_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(WINDOWSHELPER_ENABLE_COVERAGE "Enable coverage instrumentation" OFF)

if(WINDOWSHELPER_BUILD_APP AND NOT WIN32)
    # Protocol and transport archives also link into the panel modules.
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

set(WINDOWSHELPER_BSEC_LIBRARY "" CACHE FILEPATH
    "Path to the externally supplied 64-bit BSECLibrary64.lib")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)

if(WINDOWSHELPER_ENABLE_SANITIZERS AND WINDOWSHELPER_ENABLE_COVERAGE)
    message(FATAL_ERROR "Sanitizers and coverage cannot be enabled in the same build")
endif()

if((WINDOWSHELPER_ENABLE_SANITIZERS OR WINDOWSHELPER_ENABLE_COVERAGE) AND
   NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    message(FATAL_ERROR "Sanitizers and coverage require GCC or Clang")
endif()

if(WINDOWSHELPER_BUILD_FUZZERS AND
   (NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR NOT WINDOWSHELPER_ENABLE_SANITIZERS))
    message(FATAL_ERROR
        "Fuzzers require Clang and -DWINDOWSHELPER_ENABLE_SANITIZERS=ON")
endif()

# LLVM's Windows libFuzzer runtime is built against the static release CRT.
# Keep every target in a Windows fuzz build ABI-compatible with that runtime.
if(WINDOWSHELPER_BUILD_FUZZERS AND WIN32)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
    add_compile_definitions(_ITERATOR_DEBUG_LEVEL=0)
endif()

if(WINDOWSHELPER_BUILD_APP OR (BUILD_TESTING AND WINDOWSHELPER_BUILD_EXTERNAL_TESTS))
    find_package(unofficial-sqlite3 CONFIG QUIET)
    if(TARGET unofficial::sqlite3::sqlite3)
        set(WINDOWSHELPER_SQLITE_TARGET unofficial::sqlite3::sqlite3)
    else()
        find_package(SQLite3 REQUIRED)
        if(NOT TARGET SQLite3::SQLite3)
            add_library(SQLite3::SQLite3 ALIAS SQLite::SQLite3)
        endif()
        set(WINDOWSHELPER_SQLITE_TARGET SQLite3::SQLite3)
    endif()
endif()

if(WINDOWSHELPER_BUILD_APP)
    # Newer Boost distributions omit the compiled Boost.System stub.
    find_package(Boost 1.74 REQUIRED COMPONENTS program_options)
elseif(BUILD_TESTING AND WINDOWSHELPER_BUILD_EXTERNAL_TESTS)
    find_package(Boost 1.74 REQUIRED)
endif()

function(windowshelper_enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE
            /W4
            $<$<COMPILE_LANGUAGE:CXX>:/EHsc>
            $<$<COMPILE_LANGUAGE:CXX>:/permissive->
        )
        if(WINDOWSHELPER_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
        if(WINDOWSHELPER_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

function(windowshelper_enable_instrumentation target)
    if(WINDOWSHELPER_ENABLE_SANITIZERS)
        target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    elseif(WINDOWSHELPER_ENABLE_COVERAGE)
        target_compile_options(${target} PRIVATE --coverage -O0 -g)
        target_link_options(${target} PRIVATE --coverage)
    endif()
endfunction()

function(windowshelper_configure_own_target target)
    windowshelper_enable_warnings(${target})
    windowshelper_enable_instrumentation(${target})
endfunction()

function(windowshelper_allow_legacy_gui_warnings target)
    if(MSVC)
        # wxWidgets event handlers intentionally have fixed callback signatures,
        # and the legacy GUI still contains some side-effect-only locals/shadowing.
        target_compile_options(${target} PRIVATE /wd4100 /wd4189 /wd4456 /wd4458)
    endif()
endfunction()

add_subdirectory(libs)

if(BUILD_TESTING OR WINDOWSHELPER_BUILD_APP OR WINDOWSHELPER_BUILD_FUZZERS)
    add_library(windowshelper_protocols STATIC
        src/CanCodecs.cpp
        src/MacroKeyFrame.cpp
        src/ModbusClient.cpp
        src/ModbusItemRender.cpp
        src/SensorDataParser.cpp
        src/TcpMessageParser.cpp
    )
    target_include_directories(windowshelper_protocols PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(windowshelper_protocols PUBLIC windowshelper_protocol)
    windowshelper_configure_own_target(windowshelper_protocols)

    add_library(windowshelper_automation STATIC
        src/automation/CommandTextResolver.cpp
        src/automation/ScriptCommandResolver.cpp
        src/automation/ScriptLaunchService.cpp
        src/DirectoryBackupCore.cpp
        src/DirectoryUsage.cpp
        src/SettingsIniDocument.cpp
        src/CryptoPriceParser.cpp
        src/SettingsSchema.cpp
        src/StringToCEscaper.cpp
        src/TimeTrackerLogic.cpp
    )
    target_include_directories(windowshelper_automation PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    windowshelper_configure_own_target(windowshelper_automation)

    add_library(windowshelper_platform STATIC
        src/CorsairLightingEffects.cpp
        src/platform/StandardBackupFileSystem.cpp
        src/platform/StandardFileSystem.cpp
        src/platform/KeyboardInput.cpp
        src/platform/SystemClock.cpp
        src/platform/SystemCommandRunner.cpp
    )
    target_include_directories(windowshelper_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(windowshelper_platform PRIVATE
        $<$<PLATFORM_ID:Windows>:WIN32_LEAN_AND_MEAN;NOMINMAX>
    )
    windowshelper_configure_own_target(windowshelper_platform)

    add_library(WindowsHelper::Protocols ALIAS windowshelper_protocols)
    add_library(WindowsHelper::Automation ALIAS windowshelper_automation)
    add_library(WindowsHelper::Platform ALIAS windowshelper_platform)
endif()

# Headless application services. These used to live in the WindowsHelper
# executable, which made the "composition root holds wiring, not business
# logic" rule unenforceable: everything reached wxWidgets through pch.hpp.
#
# This target needs Boost headers and SQLite, and those are only located in the
# configurations that ask for them. It used to share the block above, so the
# dependency-free core configuration - the one CI builds - defined a target that
# linked Boost::headers without any find_package(Boost) ever having run, and
# failed at generate time. The guard is the same one windowshelper_persistence
# uses, for the same reason.
if(WINDOWSHELPER_BUILD_APP OR (BUILD_TESTING AND WINDOWSHELPER_BUILD_EXTERNAL_TESTS))
    # The headless application services, split into the layers their includes
    # already describe. This was one 43-file target called
    # windowshelper_services: "headless" is a boundary, not a responsibility, so
    # everything linked everything and a change to the HID driver relinked the
    # Modbus tests.
    #
    # The dependencies run one way: modbus and can sit on io, io and desktop sit
    # on core, and core sits on nothing. The only edges that used to point the
    # wrong way were CustomMacro reaching ImageRecognition and Sensors; those are
    # now the IScreenAutomation and IMeasurementSink ports.
    add_library(windowshelper_core STATIC
        src/BackupSettings.cpp
        src/BsecHandler.cpp
        src/CmdExecutor.cpp
        src/DefaultCommandsFile.cpp
        src/CryptoPrice.cpp
        src/CustomMacro.cpp
        src/KeyScanCodes.cpp
        src/MacroActions.cpp
        src/MacroSettings.cpp
        src/DatabaseImpl.cpp
        src/DatabaseLogic.cpp
        src/DirectoryBackup.cpp
        src/GraphGenerator.cpp
        src/HotkeyRegistry.cpp
        src/Logger.cpp
        src/MeasurementRepository.cpp
        src/PathSeparator.cpp
        src/ScriptLauncher.cpp
        src/Settings.cpp
        src/Utils.cpp
        src/utils/WindowsCommand.cpp
        src/WorkingDays.cpp
        src/WorkingDaysCalendar.cpp
        src/utils/TextStyleXml.cpp
        src/utils/XmlDocument.cpp
    )
    target_include_directories(windowshelper_core PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/interface"
        "${CMAKE_CURRENT_SOURCE_DIR}/libs"
    )
    target_link_libraries(windowshelper_core PUBLIC
        windowshelper_automation
        windowshelper_protocols
        Boost::headers
        ${WINDOWSHELPER_SQLITE_TARGET}
    )
    target_precompile_headers(windowshelper_core PRIVATE src/pch_core.hpp)
    target_compile_definitions(windowshelper_core PRIVATE
        # UNICODE keeps the wide Win32 entry points selected. The application
        # target inherits these from wxWidgets; a headless target has to say so.
        $<$<PLATFORM_ID:Windows>:_CRT_SECURE_NO_WARNINGS;WIN32_LEAN_AND_MEAN;NOMINMAX;_WIN32_WINNT=0x0601;UNICODE;_UNICODE>
    )
    windowshelper_configure_own_target(windowshelper_core)
    # Observer and device callbacks here have fixed signatures for the same
    # reason the GUI ones do, so they carry the same narrow suppression set.
    windowshelper_allow_legacy_gui_warnings(windowshelper_core)

    add_library(windowshelper_desktop STATIC
        src/Alarms.cpp
        src/AntiLock.cpp
        src/IdlePowerSaver.cpp
        src/ImageRecognition.cpp
        src/PrintScreenSaver.cpp
        src/TerminalHotkey.cpp
        src/platform/ScreenAutomation.cpp
    )
    target_include_directories(windowshelper_desktop PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/interface"
        "${CMAKE_CURRENT_SOURCE_DIR}/libs"
    )
    target_link_libraries(windowshelper_desktop PUBLIC
        windowshelper_core
    )
    target_precompile_headers(windowshelper_desktop PRIVATE src/pch_core.hpp)
    target_compile_definitions(windowshelper_desktop PRIVATE
        # UNICODE keeps the wide Win32 entry points selected. The application
        # target inherits these from wxWidgets; a headless target has to say so.
        $<$<PLATFORM_ID:Windows>:_CRT_SECURE_NO_WARNINGS;WIN32_LEAN_AND_MEAN;NOMINMAX;_WIN32_WINNT=0x0601;UNICODE;_UNICODE>
    )
    windowshelper_configure_own_target(windowshelper_desktop)
    # Observer and device callbacks here have fixed signatures for the same
    # reason the GUI ones do, so they carry the same narrow suppression set.
    windowshelper_allow_legacy_gui_warnings(windowshelper_desktop)

    add_library(windowshelper_io STATIC
        src/CorsairHid.cpp
        src/CorsairLighting.cpp
        src/RazerMouse.cpp
        src/Sensors.cpp
        src/SerialPort.cpp
        src/SerialPortBase.cpp
        src/SerialTcpBackend.cpp
        src/Server.cpp
        src/Session.cpp
        src/TcpMessageExecutor.cpp
        src/utils/AsyncSerial.cpp
    )
    target_include_directories(windowshelper_io PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/interface"
        "${CMAKE_CURRENT_SOURCE_DIR}/libs"
    )
    target_link_libraries(windowshelper_io PUBLIC
        windowshelper_core
    )
    target_precompile_headers(windowshelper_io PRIVATE src/pch_core.hpp)
    target_compile_definitions(windowshelper_io PRIVATE
        # UNICODE keeps the wide Win32 entry points selected. The application
        # target inherits these from wxWidgets; a headless target has to say so.
        $<$<PLATFORM_ID:Windows>:_CRT_SECURE_NO_WARNINGS;WIN32_LEAN_AND_MEAN;NOMINMAX;_WIN32_WINNT=0x0601;UNICODE;_UNICODE>
    )
    windowshelper_configure_own_target(windowshelper_io)
    # Observer and device callbacks here have fixed signatures for the same
    # reason the GUI ones do, so they carry the same narrow suppression set.
    windowshelper_allow_legacy_gui_warnings(windowshelper_io)

    add_library(windowshelper_can STATIC
        src/CanDeviceFactory.cpp
        src/CanDeviceLawicel.cpp
        src/CanDeviceStm32.cpp
        src/CanEntryHandler.cpp
        src/CanFrameLog.cpp
        src/CanIsoTpEndpoint.cpp
        src/CanScriptHandler.cpp
        src/CanSerialPort.cpp
        src/CanXmlLoaders.cpp
        src/DidHandler.cpp
    )
    target_include_directories(windowshelper_can PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/interface"
        "${CMAKE_CURRENT_SOURCE_DIR}/libs"
    )
    target_link_libraries(windowshelper_can PUBLIC
        windowshelper_core
        windowshelper_io
    )
    target_precompile_headers(windowshelper_can PRIVATE src/pch_core.hpp)
    target_compile_definitions(windowshelper_can PRIVATE
        # UNICODE keeps the wide Win32 entry points selected. The application
        # target inherits these from wxWidgets; a headless target has to say so.
        $<$<PLATFORM_ID:Windows>:_CRT_SECURE_NO_WARNINGS;WIN32_LEAN_AND_MEAN;NOMINMAX;_WIN32_WINNT=0x0601;UNICODE;_UNICODE>
    )
    windowshelper_configure_own_target(windowshelper_can)
    # Observer and device callbacks here have fixed signatures for the same
    # reason the GUI ones do, so they carry the same narrow suppression set.
    windowshelper_allow_legacy_gui_warnings(windowshelper_can)

    add_library(windowshelper_modbus STATIC
        src/ModbusFrameLog.cpp
        src/ModbusHandler.cpp
        src/ModbusJsonPersistence.cpp
        src/ModbusXmlLoaders.cpp
        src/ModbusValueIo.cpp
        src/ModbusMasterSerialPort.cpp
    )
    target_include_directories(windowshelper_modbus PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/interface"
        "${CMAKE_CURRENT_SOURCE_DIR}/libs"
    )
    target_link_libraries(windowshelper_modbus PUBLIC
        windowshelper_core
        windowshelper_io
    )
    target_precompile_headers(windowshelper_modbus PRIVATE src/pch_core.hpp)
    target_compile_definitions(windowshelper_modbus PRIVATE
        # UNICODE keeps the wide Win32 entry points selected. The application
        # target inherits these from wxWidgets; a headless target has to say so.
        $<$<PLATFORM_ID:Windows>:_CRT_SECURE_NO_WARNINGS;WIN32_LEAN_AND_MEAN;NOMINMAX;_WIN32_WINNT=0x0601;UNICODE;_UNICODE>
    )
    windowshelper_configure_own_target(windowshelper_modbus)
    # Observer and device callbacks here have fixed signatures for the same
    # reason the GUI ones do, so they carry the same narrow suppression set.
    windowshelper_allow_legacy_gui_warnings(windowshelper_modbus)

endif()

if(WINDOWSHELPER_BUILD_APP OR (BUILD_TESTING AND WINDOWSHELPER_BUILD_EXTERNAL_TESTS))
    add_library(windowshelper_persistence STATIC
        src/TimeTracker.cpp
        src/TimeTrackerStorage.cpp
    )
    target_include_directories(windowshelper_persistence PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(windowshelper_persistence PUBLIC Boost::headers ${WINDOWSHELPER_SQLITE_TARGET})
    windowshelper_configure_own_target(windowshelper_persistence)
    add_library(WindowsHelper::Persistence ALIAS windowshelper_persistence)
endif()

if(BUILD_TESTING)
    add_library(windowshelper_test_framework STATIC tests/TestFramework.cpp)
    target_include_directories(windowshelper_test_framework PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/tests")
    windowshelper_configure_own_target(windowshelper_test_framework)

    add_executable(WindowsHelperCoreTests
        tests/BitfieldTests.cpp
        tests/CanCodecTests.cpp
        tests/CanModelsTests.cpp
        tests/CommandTextResolverTests.cpp
        tests/CorsairLightingTests.cpp
        tests/RazerMouseTests.cpp
        tests/CryptoPriceParserTests.cpp
        tests/DirectoryBackupTests.cpp
        tests/HotkeyRegistryTests.cpp
        tests/HexBytesTests.cpp
        tests/EnumNameTableTests.cpp
        tests/UdsRawScriptTests.cpp
        tests/UdsCodesTests.cpp
        tests/SourceFileNameTests.cpp
        tests/DirectoryUsageTests.cpp
        tests/LogFileSearchTests.cpp
        tests/SettingsWriterTests.cpp
        tests/ModbusEvolutionTests.cpp
        tests/ModbusItemRenderTests.cpp
        tests/ModbusValueIoTests.cpp
        src/ModbusValueIo.cpp
        tests/ModbusClientTests.cpp
        tests/ObserverTests.cpp
        tests/PresentationModelTests.cpp
        tests/ScriptLaunchServiceTests.cpp
        tests/SingletonTests.cpp
        src/HotkeyRegistry.cpp
        tests/IsoTpTests.cpp
        tests/MacroKeyFrameTests.cpp
        tests/MeasurementTests.cpp
        tests/NumberParsingTests.cpp
        tests/SensorDataParserTests.cpp
        tests/SettingsIniDocumentTests.cpp
        tests/SettingsSchemaTests.cpp
        tests/Sha256Tests.cpp
        tests/StringEscaperTests.cpp
        tests/TcpMessageParserTests.cpp
    )
    target_include_directories(WindowsHelperCoreTests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    )
    # SettingsSchemaTests checks the settings.ini this project ships as an
    # example against the schema, so it has to be able to find it.
    target_compile_definitions(WindowsHelperCoreTests PRIVATE
        WINDOWSHELPER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    target_link_libraries(WindowsHelperCoreTests PRIVATE
        WindowsHelper::Protocols
        WindowsHelper::Automation
        WindowsHelper::Platform
        windowshelper_test_framework
    )
    windowshelper_configure_own_target(WindowsHelperCoreTests)
    add_test(NAME WindowsHelper.Core COMMAND WindowsHelperCoreTests)

    # The GUI-free rule is only real if it breaks the build. Everything in the
    # headless targets used to include pch.hpp, which pulled wxWidgets and every
    # panel in, so nothing stopped a service from calling wxGetApp().
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME WindowsHelper.HeadlessBoundary
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_headless_boundary.py")

        # ADR-0004 requires source changes in both build systems, but only CMake
        # was ever checked, so nine sources reached MSBuild-breaking drift
        # unnoticed. CI builds CMake; this is what watches the other half.
        add_test(NAME WindowsHelper.ProjectSync
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_project_sync.py")
    endif()

    if(WINDOWSHELPER_BUILD_EXTERNAL_TESTS)
        find_package(GTest CONFIG REQUIRED)

        add_executable(WindowsHelperExternalTests
            src/WorkingDaysCalendar.cpp
            src/ModbusJsonPersistence.cpp
            tests/ModbusJsonPersistenceTests.cpp
            tests/WorkingDaysCalendarTests.cpp
            tests/TimeTrackerTests.cpp
            tests/TimeTrackerStorageTests.cpp
        )
        target_include_directories(WindowsHelperExternalTests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests"
        )
        target_link_libraries(WindowsHelperExternalTests PRIVATE
            WindowsHelper::Persistence
            WindowsHelper::Automation
            windowshelper_test_framework
            Boost::headers
        )
        windowshelper_configure_own_target(WindowsHelperExternalTests)
        add_test(NAME WindowsHelper.External COMMAND WindowsHelperExternalTests)

        add_executable(WindowsHelperModbusTests
            src/utils/AsyncSerial.cpp
            src/ModbusJsonPersistence.cpp
            tests/AsyncSerialTcpTests.cpp
            tests/GTestMain.cpp
            tests/ModbusConditionalColorsTests.cpp
            tests/ModbusCustomCommandTests.cpp
            tests/ModbusJsonDeviceFileTests.cpp
            tests/ModbusProtocolTests.cpp
            tests/ModbusRegisterEditorTests.cpp
            tests/ModbusRegisterGroupingTests.cpp
            tests/ModbusSpecialRegisterTests.cpp
            tests/ModbusRegisterValueCodecTests.cpp
            tests/PendingModbusRowUpdatesTests.cpp
            tests/SerialPortConnectionStatusTests.cpp
        )
        target_include_directories(WindowsHelperModbusTests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
        )
        target_compile_definitions(WindowsHelperModbusTests PRIVATE
            UNIT_TESTS
            $<$<PLATFORM_ID:Windows>:_WIN32_WINNT=0x0601>
        )
        target_link_libraries(WindowsHelperModbusTests PRIVATE
            GTest::gtest
            Boost::headers
        )
        if(WIN32)
            target_link_libraries(WindowsHelperModbusTests PRIVATE Ws2_32)
        endif()
        windowshelper_configure_own_target(WindowsHelperModbusTests)
        add_test(NAME WindowsHelper.Modbus COMMAND WindowsHelperModbusTests)
    endif()
endif()

if(WINDOWSHELPER_BUILD_FUZZERS)
    foreach(fuzzer IN ITEMS MacroKeyFrame NetworkMessage ProtocolParsers)
        add_executable(WindowsHelper${fuzzer}Fuzzer "fuzz/${fuzzer}Fuzz.cpp")
        target_link_libraries(WindowsHelper${fuzzer}Fuzzer PRIVATE WindowsHelper::Protocols)
        target_compile_options(WindowsHelper${fuzzer}Fuzzer PRIVATE -fsanitize=fuzzer)
        target_link_options(WindowsHelper${fuzzer}Fuzzer PRIVATE -fsanitize=fuzzer)
        windowshelper_configure_own_target(WindowsHelper${fuzzer}Fuzzer)
    endforeach()
endif()

if(NOT WINDOWSHELPER_BUILD_APP)
    return()
endif()

# Prefer the config package supplied by vcpkg, but retain compatibility with
# distro-provided wxWidgets packages on Linux.
find_package(wxWidgets CONFIG QUIET)
if(wxWidgets_FOUND AND TARGET wx::core)
    get_target_property(WINDOWSHELPER_WX_CORE_TYPE wx::core TYPE)
    if(WINDOWSHELPER_WX_CORE_TYPE STREQUAL "STATIC_LIBRARY")
        message(FATAL_ERROR "WindowsHelper and its panel plugins require shared wxWidgets libraries")
    endif()
    set(WINDOWSHELPER_WX_LIBRARIES
        wx::core
        wx::base
        wx::aui
        wx::stc
        wx::propgrid
    )
else()
    set(wxWidgets_USE_STATIC OFF)
    find_package(wxWidgets REQUIRED COMPONENTS core base aui stc propgrid)
    include("${wxWidgets_USE_FILE}")
    set(WINDOWSHELPER_WX_LIBRARIES ${wxWidgets_LIBRARIES})
endif()

# fmt is only reached from non-Windows code: Logger.hpp guards its includes
# with #ifndef _WIN32, and the three fmt::format calls in CustomMacro.cpp are in
# the POSIX half of an #ifdef _WIN32/#else. Requiring it on Windows made the
# Windows build fail on a package it never links a symbol from.
if(NOT WIN32)
    find_package(fmt CONFIG REQUIRED)
    set(WINDOWSHELPER_FMT_LIBRARY fmt::fmt)
endif()
find_package(Threads REQUIRED)
# Some Paho packages reference OpenSSL targets without loading the dependency.
find_package(OpenSSL REQUIRED COMPONENTS SSL)
find_package(eclipse-paho-mqtt-c CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

add_library(windowshelper_protocol_servers STATIC
    src/ModbusSlave.cpp
    src/ModbusSlaveService.cpp
    src/MqttBroker.cpp
)
target_include_directories(windowshelper_protocol_servers PUBLIC src)
target_link_libraries(windowshelper_protocol_servers PUBLIC Boost::headers Threads::Threads)
if(WIN32)
    target_compile_definitions(windowshelper_protocol_servers PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
    target_link_libraries(windowshelper_protocol_servers PUBLIC ws2_32 mswsock)
endif()
windowshelper_configure_own_target(windowshelper_protocol_servers)

add_library(windowshelper_mqtt STATIC
    src/MqttClient.cpp
    src/MqttConfig.cpp
)
target_include_directories(windowshelper_mqtt PUBLIC src)
target_link_libraries(windowshelper_mqtt PRIVATE
    eclipse-paho-mqtt-c::paho-mqtt3as nlohmann_json::nlohmann_json Threads::Threads
)
set_target_properties(windowshelper_mqtt PROPERTIES POSITION_INDEPENDENT_CODE ON)
windowshelper_configure_own_target(windowshelper_mqtt)

# vcpkg (Windows) ships a lodepng CONFIG package; Linux distro packages
# (e.g. Debian's liblodepng-dev) do not, so fall back to cmake/Findlodepng.cmake.
find_package(lodepng CONFIG QUIET)
if(NOT TARGET lodepng)
    find_package(lodepng MODULE REQUIRED)
endif()
if(NOT TARGET lodepng)
    message(FATAL_ERROR "The lodepng package was found, but its 'lodepng' target is missing")
endif()

if(TARGET windowshelper_core)
    target_link_libraries(windowshelper_core PUBLIC ${WINDOWSHELPER_FMT_LIBRARY} lodepng Threads::Threads)
endif()

if(WINDOWSHELPER_USE_HIDAPI)
    # vcpkg (Windows) ships a hidapi CONFIG package; Linux distro packages
    # (e.g. Debian's libhidapi-dev) do not, so fall back to cmake/Findhidapi.cmake.
    find_package(hidapi CONFIG QUIET)
    if(NOT TARGET hidapi::hidapi)
        find_package(hidapi MODULE REQUIRED)
    endif()
    if(NOT TARGET hidapi::hidapi)
        message(FATAL_ERROR "The hidapi package was found, but its 'hidapi::hidapi' target is missing")
    endif()
endif()

if(WINDOWSHELPER_USE_OPENCV)
    find_package(OpenCV CONFIG REQUIRED)
endif()

set(WINDOWSHELPER_SOURCES
    src/ExceptionHandler.cpp
    src/WindowsHelper.cpp
)

set(WINDOWSHELPER_GUI_SOURCES
    src/gui/AlarmPanel.cpp
    src/gui/BitFieldEditorDialog.cpp
    src/gui/CmdExecutorPanel.cpp
    src/gui/ConfigurationBackup.cpp
    src/gui/CorsairLightingPanel.cpp
    src/gui/DebugPanel.cpp
    src/gui/EscaperPanel.cpp
    src/gui/FilePanel.cpp
    src/gui/LogPanel.cpp
    src/gui/MainFrame.cpp
    src/gui/BackupProgressDialog.cpp
    src/gui/GridBuilder.cpp
    src/gui/KeyboardKeyDialog.cpp
    src/gui/MenuCommand.cpp
    src/gui/MainFrameAccess.cpp
    src/gui/MainPanel.cpp
    src/gui/NotificationPresenter.cpp
    src/gui/Prompts.cpp
    src/gui/RazerMousePanel.cpp
    src/gui/SettingsDialog.cpp
    src/gui/StatusLabel.cpp
    src/gui/TimeTrackerPanel.cpp
    src/gui/TextStylePanel.cpp
    src/gui/TrayIcon.cpp
    src/gui/WxClipboard.cpp
)

set(WINDOWSHELPER_PLUGIN_GUI_SOURCES
    src/plugins/BusPluginSupport.cpp
    src/gui/BitFieldEditorDialog.cpp
    src/gui/GridBuilder.cpp
    src/gui/LogRecordingBar.cpp
    src/gui/MenuCommand.cpp
    src/gui/Prompts.cpp
    src/gui/StatusLabel.cpp
    src/gui/TextStylePanel.cpp
    src/gui/WxClipboard.cpp
)

if(WIN32)
    list(APPEND WINDOWSHELPER_SOURCES
        libs/enumser/enumser.cpp
        cmake/WindowsHelper.rc
    )
    # enumser is legacy third-party code stored in its original Windows codepage.
    set_source_files_properties(libs/enumser/enumser.cpp PROPERTIES
        COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:MSVC>:/wd4828>"
    )
endif()

set(WINDOWSHELPER_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${WINDOWSHELPER_GENERATED_DIR}")

# commitid.h is regenerated on every build, not at configure time: the old
# execute_process block froze the id at whatever HEAD was when CMake last
# ran, so incremental builds carried a stale commit id until the next
# reconfigure. The script only rewrites the header when its content changes,
# so ordinary rebuilds recompile nothing.
set(WINDOWSHELPER_COMMITID_ARGS
    -DCOMMITID_TEMPLATE=${CMAKE_CURRENT_SOURCE_DIR}/cmake/commitid.h.in
    -DCOMMITID_OUTPUT=${WINDOWSHELPER_GENERATED_DIR}/commitid.h
    -DCOMMITID_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -DCOMMITID_FALLBACK_TAG=${PROJECT_VERSION}
    -DCOMMITID_PREFIX=WINDOWSHELPER
)
# Once at configure time, so the header exists before the first build...
execute_process(COMMAND "${CMAKE_COMMAND}" ${WINDOWSHELPER_COMMITID_ARGS}
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateCommitId.cmake")
# ...and again before every build of the targets that include it.
add_custom_target(windowshelper_commitid
    COMMAND "${CMAKE_COMMAND}" ${WINDOWSHELPER_COMMITID_ARGS}
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateCommitId.cmake"
    COMMENT "Refreshing commitid.h"
    VERBATIM
)

add_library(windowshelper_gui STATIC ${WINDOWSHELPER_GUI_SOURCES})
add_library(WindowsHelper::Gui ALIAS windowshelper_gui)
add_executable(WindowsHelper WIN32 ${WINDOWSHELPER_SOURCES})

add_library(WindowsHelperCan MODULE
    ${WINDOWSHELPER_PLUGIN_GUI_SOURCES}
    src/plugins/CanPlugin.cpp
    src/gui/CanPanel/CanLogPanel.cpp
    src/gui/CanPanel/CanPanel.cpp
    src/gui/CanPanel/CanScriptPanel.cpp
    src/gui/CanPanel/CanGrids.cpp
    src/gui/CanPanel/CanSenderPanel.cpp
    src/gui/CanPanel/CanUdsRawDialog.cpp
    src/gui/DidPanel.cpp
)
add_library(WindowsHelperModbus MODULE
    ${WINDOWSHELPER_PLUGIN_GUI_SOURCES}
    src/plugins/ModbusPlugin.cpp
    src/gui/ModbusDialogs.cpp
    src/gui/ModbusGraphView.cpp
    src/gui/ModbusDataPanel.cpp
    src/gui/ModbusMasterPanel.cpp
)
add_library(WindowsHelperMqtt MODULE
    src/plugins/BusPluginSupport.cpp
    src/plugins/MqttPlugin.cpp
    src/gui/MqttPanel.cpp
    src/gui/MqttWorkspace.cpp
)
add_library(WindowsHelperProtocolServers MODULE
    src/plugins/ProtocolServersPlugin.cpp
    src/gui/ProtocolServersPanel.cpp
    src/gui/ProtocolServersWorkspace.cpp
)
set(WINDOWSHELPER_PANEL_PLUGINS WindowsHelperCan WindowsHelperModbus WindowsHelperMqtt WindowsHelperProtocolServers)
add_dependencies(WindowsHelper ${WINDOWSHELPER_PANEL_PLUGINS})
set_target_properties(${WINDOWSHELPER_PANEL_PLUGINS} PROPERTIES
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:WindowsHelper>"
    RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:WindowsHelper>"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    foreach(target IN LISTS WINDOWSHELPER_PANEL_PLUGINS)
        target_link_options(${target} PRIVATE "LINKER:--exclude-libs,ALL")
    endforeach()
endif()

set(WINDOWSHELPER_APP_TARGETS WindowsHelper windowshelper_gui ${WINDOWSHELPER_PANEL_PLUGINS})
foreach(target IN LISTS WINDOWSHELPER_APP_TARGETS)
    add_dependencies(${target} windowshelper_commitid)
    target_precompile_headers(${target} PRIVATE src/pch.hpp)
    # The generated dir sits before src/: the MSBuild pre-build event writes
    # its own commitid.h into src/, and with src/ first that stale copy
    # silently shadowed the one this build just generated.
    target_include_directories(${target} PRIVATE
        "${WINDOWSHELPER_GENERATED_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/libs"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/interface"
    )
    target_compile_definitions(${target} PRIVATE
        WINDOWSHELPER_CMAKE_BUILD
        $<$<PLATFORM_ID:Windows>:_CRT_SECURE_NO_WARNINGS;WIN32_LEAN_AND_MEAN;NOMINMAX;_WIN32_WINNT=0x0601>
        $<$<BOOL:${WINDOWSHELPER_USE_HIDAPI}>:USE_HIDAPI>
        $<$<BOOL:${WINDOWSHELPER_USE_OPENCV}>:USE_OPENCV>
        $<$<BOOL:${WINDOWSHELPER_USE_BSEC}>:USE_BSEC>
    )
    windowshelper_configure_own_target(${target})
    windowshelper_allow_legacy_gui_warnings(${target})
endforeach()

set(WINDOWSHELPER_APP_LIBRARIES
    WindowsHelper::Protocols
    WindowsHelper::Persistence
    WindowsHelper::Automation
    WindowsHelper::Platform
    ${WINDOWSHELPER_WX_LIBRARIES}
    Boost::headers
    Boost::program_options
    ${WINDOWSHELPER_FMT_LIBRARY}
    Threads::Threads
    ${WINDOWSHELPER_SQLITE_TARGET}
    lodepng
    ${CMAKE_DL_LIBS}
)

set(WINDOWSHELPER_HOST_SERVICES windowshelper_core windowshelper_desktop windowshelper_io)
target_link_libraries(windowshelper_gui PRIVATE ${WINDOWSHELPER_HOST_SERVICES} ${WINDOWSHELPER_APP_LIBRARIES})
target_link_libraries(WindowsHelper PRIVATE
    WindowsHelper::Gui
    ${WINDOWSHELPER_HOST_SERVICES}
    ${WINDOWSHELPER_APP_LIBRARIES}
)
target_link_libraries(WindowsHelperCan PRIVATE windowshelper_can ${WINDOWSHELPER_APP_LIBRARIES})
target_link_libraries(WindowsHelperModbus PRIVATE windowshelper_modbus ${WINDOWSHELPER_APP_LIBRARIES})
target_link_libraries(WindowsHelperMqtt PRIVATE windowshelper_mqtt windowshelper_core
    nlohmann_json::nlohmann_json ${WINDOWSHELPER_APP_LIBRARIES})
target_link_libraries(WindowsHelperProtocolServers PRIVATE windowshelper_protocol_servers
    nlohmann_json::nlohmann_json ${WINDOWSHELPER_APP_LIBRARIES})
if(WIN32)
    target_link_libraries(WindowsHelperMqtt PRIVATE Advapi32)
endif()

if(WINDOWSHELPER_USE_HIDAPI)
    target_link_libraries(windowshelper_gui PRIVATE hidapi::hidapi)
    target_link_libraries(WindowsHelper PRIVATE hidapi::hidapi)
    if(WIN32)
        target_compile_definitions(windowshelper_io PRIVATE USE_HIDAPI)
        target_link_libraries(windowshelper_io PRIVATE hidapi::hidapi)
    endif()
endif()

if(WINDOWSHELPER_USE_OPENCV)
    target_include_directories(windowshelper_gui PRIVATE ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(windowshelper_gui PRIVATE ${OpenCV_LIBS})
    target_include_directories(WindowsHelper PRIVATE ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(WindowsHelper PRIVATE ${OpenCV_LIBS})
endif()

if(WINDOWSHELPER_USE_BSEC)
    if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "WINDOWSHELPER_USE_BSEC requires a 64-bit Windows build")
    endif()
    if(NOT WINDOWSHELPER_BSEC_LIBRARY OR NOT EXISTS "${WINDOWSHELPER_BSEC_LIBRARY}")
        message(FATAL_ERROR
            "WINDOWSHELPER_USE_BSEC requires -DWINDOWSHELPER_BSEC_LIBRARY=<path-to-BSECLibrary64.lib>")
    endif()
    target_link_libraries(windowshelper_gui PRIVATE "${WINDOWSHELPER_BSEC_LIBRARY}")
    target_link_libraries(WindowsHelper PRIVATE "${WINDOWSHELPER_BSEC_LIBRARY}")
endif()

if(WIN32)
    foreach(target IN LISTS WINDOWSHELPER_PANEL_PLUGINS)
        target_link_libraries(${target} PRIVATE Shlwapi Urlmon Wlanapi)
    endforeach()
    target_link_libraries(windowshelper_gui PRIVATE
        Dbghelp
        PowrProf
        Shlwapi
        Urlmon
        Wlanapi
        Wtsapi32
    )
    target_link_libraries(WindowsHelper PRIVATE
        Dbghelp
        PowrProf
        Shlwapi
        Urlmon
        Wlanapi
        Wtsapi32
    )
endif()

install(TARGETS WindowsHelper ${WINDOWSHELPER_PANEL_PLUGINS}
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION bin
)
set(WINDOWSHELPER_MOSQUITTO_DIR "" CACHE PATH "Directory containing the official Mosquitto 2.1.4 Windows runtime")
if(WIN32 AND WINDOWSHELPER_MOSQUITTO_DIR)
    file(STRINGS "${WINDOWSHELPER_MOSQUITTO_DIR}/ChangeLog.txt" WINDOWSHELPER_MOSQUITTO_RELEASE LIMIT_COUNT 1)
    if(NOT WINDOWSHELPER_MOSQUITTO_RELEASE MATCHES "^2[.]1[.]4 - ")
        message(FATAL_ERROR "WINDOWSHELPER_MOSQUITTO_DIR must point to the Mosquitto 2.1.4 Windows runtime.")
    endif()
    set(WINDOWSHELPER_MOSQUITTO_FILES)
    foreach(file mosquitto.exe mosquitto_signal.exe mosquitto_passwd.exe NOTICE.md epl-v20 edl-v10)
        if(NOT EXISTS "${WINDOWSHELPER_MOSQUITTO_DIR}/${file}")
            message(FATAL_ERROR "Missing Mosquitto runtime file: ${file}")
        endif()
        list(APPEND WINDOWSHELPER_MOSQUITTO_FILES "${WINDOWSHELPER_MOSQUITTO_DIR}/${file}")
    endforeach()
    file(GLOB WINDOWSHELPER_MOSQUITTO_DLLS CONFIGURE_DEPENDS "${WINDOWSHELPER_MOSQUITTO_DIR}/*.dll")
    list(APPEND WINDOWSHELPER_MOSQUITTO_FILES ${WINDOWSHELPER_MOSQUITTO_DLLS})
    add_custom_command(TARGET WindowsHelperProtocolServers POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:WindowsHelperProtocolServers>/mosquitto"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${WINDOWSHELPER_MOSQUITTO_FILES}
            "$<TARGET_FILE_DIR:WindowsHelperProtocolServers>/mosquitto"
        VERBATIM
    )
    install(FILES ${WINDOWSHELPER_MOSQUITTO_FILES} DESTINATION bin/mosquitto)
endif()
if(WIN32)
    get_target_property(WINDOWSHELPER_PAHO_TYPE eclipse-paho-mqtt-c::paho-mqtt3as TYPE)
    if(WINDOWSHELPER_PAHO_TYPE STREQUAL "SHARED_LIBRARY")
        install(CODE [[
            if(POLICY CMP0207)
                cmake_policy(SET CMP0207 NEW)
            endif()
        ]])
        install(IMPORTED_RUNTIME_ARTIFACTS eclipse-paho-mqtt-c::paho-mqtt3as
            RUNTIME_DEPENDENCY_SET windowshelper_mqtt_runtime RUNTIME DESTINATION bin)
        install(RUNTIME_DEPENDENCY_SET windowshelper_mqtt_runtime
            DESTINATION bin
            DIRECTORIES "$<TARGET_FILE_DIR:eclipse-paho-mqtt-c::paho-mqtt3as>"
            PRE_EXCLUDE_REGEXES "^api-ms-" "^ext-ms-"
            POST_EXCLUDE_REGEXES "[/\\\\][Ss][Yy][Ss][Tt][Ee][Mm]32[/\\\\]")
    endif()
endif()

# Tests that link against the application.
#
# These compile the same sources the application does, and those sources
# include the wxWidgets precompiled header - which is why these targets only
# exist in an application build. Logger.cpp is replaced by a headless stand-in
# so no wxApp instance is needed.
#
#   WindowsHelperE2ETests - drives the production transports over real sockets
#   WindowsHelperAppTests - unit tests for code that needs the application build
if(BUILD_TESTING)
    find_package(GTest CONFIG REQUIRED)

    set(WINDOWSHELPER_MQTT_TEST_OPENSSL "" CACHE FILEPATH
        "OpenSSL executable for running the broker integration tests with WINDOWSHELPER_MOSQUITTO_DIR")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WINDOWSHELPER_MQTT_TEST_OPENSSL)
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
    endif()

    function(windowshelper_add_serial_integration_test name target)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_test(NAME ${name}
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/run_virtual_serial_tests.py"
                    $<TARGET_FILE:${target}> ${ARGN})
        else()
            add_test(NAME ${name} COMMAND ${target} ${ARGN})
        endif()
    endfunction()

    add_executable(WindowsHelperMqttTests tests/e2e/MqttClientTests.cpp)
    target_link_libraries(WindowsHelperMqttTests PRIVATE windowshelper_mqtt windowshelper_protocol_servers GTest::gtest_main)
    target_compile_definitions(WindowsHelperMqttTests PRIVATE $<$<PLATFORM_ID:Windows>:_CRT_SECURE_NO_WARNINGS>)
    windowshelper_configure_own_target(WindowsHelperMqttTests)
    add_test(NAME WindowsHelper.Mqtt COMMAND WindowsHelperMqttTests --gtest_filter=MqttConfig.*)
    if(WINDOWSHELPER_MQTT_TEST_OPENSSL)
        if(NOT EXISTS "${WINDOWSHELPER_MQTT_TEST_OPENSSL}" OR IS_DIRECTORY "${WINDOWSHELPER_MQTT_TEST_OPENSSL}")
            message(FATAL_ERROR "WINDOWSHELPER_MQTT_TEST_OPENSSL must point to an OpenSSL executable: ${WINDOWSHELPER_MQTT_TEST_OPENSSL}")
        endif()
        if(NOT EXISTS "${WINDOWSHELPER_MOSQUITTO_DIR}/mosquitto.exe")
            message(FATAL_ERROR "Set WINDOWSHELPER_MOSQUITTO_DIR to the Mosquitto runtime to run the broker tests")
        endif()
        add_test(NAME WindowsHelper.MqttBroker
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/run_mqtt_broker_tests.py"
                --mosquitto "${WINDOWSHELPER_MOSQUITTO_DIR}/mosquitto.exe"
                --openssl "${WINDOWSHELPER_MQTT_TEST_OPENSSL}"
                --tests $<TARGET_FILE:WindowsHelperMqttTests>)
        set_tests_properties(WindowsHelper.MqttBroker PROPERTIES TIMEOUT 180)
    endif()

    add_executable(WindowsHelperProtocolServersTests tests/e2e/ProtocolServersTests.cpp)
    target_link_libraries(WindowsHelperProtocolServersTests PRIVATE windowshelper_protocol_servers GTest::gtest_main)
    target_compile_definitions(WindowsHelperProtocolServersTests PRIVATE
        $<$<PLATFORM_ID:Windows>:WIN32_LEAN_AND_MEAN;NOMINMAX;_WIN32_WINNT=0x0601;_CRT_SECURE_NO_WARNINGS>)
    windowshelper_configure_own_target(WindowsHelperProtocolServersTests)
    windowshelper_add_serial_integration_test(WindowsHelper.ProtocolServers WindowsHelperProtocolServersTests)
    set_tests_properties(WindowsHelper.ProtocolServers PROPERTIES TIMEOUT 30)

    # Both application test targets need the same include paths, definitions and
    # libraries as the application itself.
    function(windowshelper_configure_app_test target)
        target_precompile_headers(${target} PRIVATE src/pch.hpp)
        target_include_directories(${target} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/libs"
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/interface"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e"
            "${WINDOWSHELPER_GENERATED_DIR}"
        )
        target_compile_definitions(${target} PRIVATE
            WINDOWSHELPER_CMAKE_BUILD
            WINDOWSHELPER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
            $<$<PLATFORM_ID:Windows>:_CRT_SECURE_NO_WARNINGS;WIN32_LEAN_AND_MEAN;NOMINMAX;_WIN32_WINNT=0x0601>
            $<$<BOOL:${WINDOWSHELPER_USE_HIDAPI}>:USE_HIDAPI>
            $<$<BOOL:${WINDOWSHELPER_USE_OPENCV}>:USE_OPENCV>
            $<$<BOOL:${WINDOWSHELPER_USE_BSEC}>:USE_BSEC>
        )
        target_link_libraries(${target} PRIVATE
            GTest::gtest
            ${WINDOWSHELPER_APP_LIBRARIES}
        )
        if(WIN32)
            target_link_libraries(${target} PRIVATE
                Dbghelp
                PowrProf
                Shlwapi
                Urlmon
                Wlanapi
                Wtsapi32
            )
        endif()
        windowshelper_configure_own_target(${target})
        windowshelper_allow_legacy_gui_warnings(${target})
    endfunction()

    add_executable(WindowsHelperE2ETests
        tests/e2e/E2ETestMain.cpp
        tests/e2e/CanScriptE2ETests.cpp
        tests/e2e/CanTransportE2ETests.cpp
        tests/e2e/DidReaderE2ETests.cpp
        tests/e2e/IsoTpUdsE2ETests.cpp
        tests/e2e/ModbusE2ETests.cpp
        tests/e2e/ModbusEntryHandlerE2ETests.cpp
        tests/e2e/ModbusFrameLogTests.cpp
        tests/e2e/CanFrameLogTests.cpp
        tests/e2e/CanIsoTpEndpointTests.cpp
        tests/e2e/SensorPipelineE2ETests.cpp
        tests/e2e/TcpBackendE2ETests.cpp
        tests/e2e/support/CanBusSimulator.cpp
        tests/e2e/support/E2ESupport.cpp
        tests/e2e/support/HeadlessAppServices.cpp
        tests/e2e/support/HeadlessLogger.cpp
        tests/e2e/support/ModbusSlaveSimulator.cpp
        tests/e2e/support/SerialWireLink.cpp
        tests/e2e/support/UdsEcuSimulator.cpp
        src/BsecHandler.cpp
        src/CanDeviceFactory.cpp
        src/CanDeviceLawicel.cpp
        src/CanDeviceStm32.cpp
        src/CanEntryHandler.cpp
        src/CanFrameLog.cpp
        src/CanIsoTpEndpoint.cpp
        src/CanSerialPort.cpp
        src/CanScriptHandler.cpp
        src/CanXmlLoaders.cpp
        src/DidHandler.cpp
        src/ModbusFrameLog.cpp
        src/ModbusHandler.cpp
        src/ModbusJsonPersistence.cpp
        src/ModbusValueIo.cpp
        src/ModbusMasterSerialPort.cpp
        src/SerialPortBase.cpp
        src/Sensors.cpp
        src/Server.cpp
        src/Session.cpp
        src/TcpMessageExecutor.cpp
        src/Settings.cpp
        src/SettingsSchema.cpp
        src/Utils.cpp
        src/utils/WindowsCommand.cpp
        src/utils/AsyncSerial.cpp
        # Added when the XML prologue and the optional TextStyle read/write were
        # factored out of the six loaders; the loaders above call them, so
        # leaving them out only showed up as a link error.
        src/utils/TextStyleXml.cpp
        src/utils/XmlDocument.cpp
    )
    windowshelper_configure_app_test(WindowsHelperE2ETests)
    target_link_libraries(WindowsHelperE2ETests PRIVATE windowshelper_protocol_servers)

    # Every case owns loopback sockets and worker threads, so the suite is
    # given a generous budget rather than the CTest default.
    #
    # The order is shuffled on every run: these tests share the process with
    # singletons, the working directory and the loopback interface, and a suite
    # that only ever runs in one order cannot see when one test depends on
    # another. The seed is printed with the results so a failure is repeatable.
    windowshelper_add_serial_integration_test(WindowsHelper.EndToEnd WindowsHelperE2ETests --gtest_shuffle)
    set_tests_properties(WindowsHelper.EndToEnd PROPERTIES TIMEOUT 900)

    # Unit tests for code that cannot leave the application build: it either
    # includes the wxWidgets precompiled header or reaches wxWidgets types.
    add_executable(WindowsHelperAppTests
        tests/app/AppTestMain.cpp
        tests/app/AlarmTests.cpp
        tests/app/MacroExecutorLockTests.cpp
        tests/app/MacroKeyStringTests.cpp
        tests/app/MacroKeywordHelpTests.cpp
        tests/app/CmdExecutorTests.cpp
        tests/app/CryptoPriceTests.cpp
        tests/app/DirectoryBackupWrapperTests.cpp
        tests/app/MeasurementPersistenceTests.cpp
        tests/app/SettingsBindingTests.cpp
        tests/app/SettingsPagesTests.cpp
        tests/app/UtilsHexTests.cpp
        tests/app/XmlLoaderTests.cpp
        tests/e2e/support/HeadlessLogger.cpp
        src/Alarms.cpp
        src/BackupSettings.cpp
        src/CanXmlLoaders.cpp
        src/CmdExecutor.cpp
        src/DefaultCommandsFile.cpp
        src/CustomMacro.cpp
        src/MacroActions.cpp
        src/KeyScanCodes.cpp
        src/MacroSettings.cpp
        src/MacroKeyFrame.cpp
        src/ScriptLauncher.cpp
        src/HotkeyRegistry.cpp
        src/CryptoPrice.cpp
        src/DatabaseImpl.cpp
        src/DatabaseLogic.cpp
        src/DirectoryBackup.cpp
        src/GraphGenerator.cpp
        src/MeasurementRepository.cpp
        src/Settings.cpp
        src/SettingsSchema.cpp
        src/Utils.cpp
        src/utils/WindowsCommand.cpp
        # As in the end-to-end target: the XML loaders above call these, and
        # they were never added when the shared prologue was factored out.
        src/utils/TextStyleXml.cpp
        src/utils/XmlDocument.cpp
    )
    windowshelper_configure_app_test(WindowsHelperAppTests)
    add_test(NAME WindowsHelper.App COMMAND WindowsHelperAppTests --gtest_shuffle)
endif()
