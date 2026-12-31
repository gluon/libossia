### Setup ###
# Don't run tests on CI when we're building specific bindings...
if(OSSIA_CI)
  if(OSSIA_PD_ONLY OR OSSIA_MAX_ONLY OR OSSIA_PYTHON_ONLY OR OSSIA_NODEJS OR OSSIA_JAVA_ONLY OR OSSIA_UNITY3D)
    return()
  endif()
endif()

include_directories("${CMAKE_CURRENT_LIST_DIR}/catch")

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
get_target_property(OSSIA_PROTOCOLS ossia OSSIA_PROTOCOLS)

### Tests ###
ossia_add_test(PresetTest   "${CMAKE_CURRENT_SOURCE_DIR}/Preset/PresetTest.cpp")
ossia_add_test(CueTest      "${CMAKE_CURRENT_SOURCE_DIR}/Preset/CueTest.cpp")
ossia_add_test(AddressTest  "${CMAKE_CURRENT_SOURCE_DIR}/Network/AddressTest.cpp")
ossia_add_test(PathTest     "${CMAKE_CURRENT_SOURCE_DIR}/Network/PathTest.cpp")
ossia_add_test(FilterTest   "${CMAKE_CURRENT_SOURCE_DIR}/Network/FilterTest.cpp")
ossia_add_test(FuzzyTest    "${CMAKE_CURRENT_SOURCE_DIR}/Network/FuzzyTest.cpp")
ossia_add_test(WSLoggerTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/WSLogger.cpp")

# Max-independent part of ossia.router (ossia-max): the addresses it takes
ossia_add_test(RouterAddressTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/RouterAddressTest.cpp")
target_include_directories(ossia_RouterAddressTest PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src")

# The last value of each slot from one thread to another, and a cap per key on
# the values sent: ossia/detail/last_value_mailbox.hpp and rate_cap.hpp
ossia_add_test(LastValueMailboxTest "${CMAKE_CURRENT_SOURCE_DIR}/Detail/LastValueMailboxTest.cpp")
ossia_add_test(RateCapTest          "${CMAKE_CURRENT_SOURCE_DIR}/Detail/RateCapTest.cpp")

# tools/prism/oscquery-submodules.txt holds the submodules its submodules build
add_test(NAME ossia_submodule_list
         COMMAND ${CMAKE_COMMAND} "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}/.." -P "${CMAKE_CURRENT_SOURCE_DIR}/submodule_list.cmake")

if(NOT OSSIA_CI)
  # this test is too slow to run on CI
  ossia_add_test(DeviceTest   "${CMAKE_CURRENT_SOURCE_DIR}/Network/DeviceTest.cpp")
endif()


ossia_add_test(OSCTest   "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCTest.cpp")

if(NOT WIN32)
  ossia_add_test(OSC_UnixTest   "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSC_UnixTest.cpp")
  ossia_add_test(OSC_UDPTest   "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSC_UDPTest.cpp")
  ossia_add_test(OSC_TCP_SlipTest   "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSC_TCP_SlipTest.cpp")
  ossia_add_test(OSC_WS_Test   "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSC_WS_Test.cpp")
  ossia_add_test(OSC_TCP_SizeTest   "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSC_TCP_SizeTest.cpp")
  ossia_add_test(OSC_Unix_SlipTest   "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSC_Unix_SlipTest.cpp")
  ossia_add_test(OSC_Unix_SizeTest   "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSC_Unix_SizeTest.cpp")
  ossia_add_test(OSC_TCP_CobsTest   "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSC_TCP_CobsTest.cpp")
  ossia_add_test(OSC_Unix_CobsTest  "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSC_Unix_CobsTest.cpp")
  ossia_add_test(FramingTest         "${CMAKE_CURRENT_SOURCE_DIR}/Network/FramingTest.cpp")
  ossia_add_test(EncodingTest        "${CMAKE_CURRENT_SOURCE_DIR}/Network/EncodingTest.cpp")
  ossia_add_test(HttpClientRequestTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/HttpClientRequestTest.cpp")
endif()

ossia_add_test(NodeTest     "${CMAKE_CURRENT_SOURCE_DIR}/Network/NodeTest.cpp")


ossia_add_test(ValueTest                   "${CMAKE_CURRENT_SOURCE_DIR}/Editor/ValueTest.cpp")
ossia_add_test(DataspaceTest               "${CMAKE_CURRENT_SOURCE_DIR}/Editor/DataspaceTest.cpp")

if(MSVC AND NOT OSSIA_STATIC)
  add_custom_command(TARGET ossia_PresetTest POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:ossia> $<TARGET_FILE_DIR:ossia_PresetTest>
  )
endif()

if(OSSIA_EDITOR)
  ossia_add_test(AutomationTest
      "${CMAKE_CURRENT_SOURCE_DIR}/Editor/AutomationTest.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TestUtils.hpp"
      )

  if(NOT OSSIA_CI)
    # this test is too reliant on specific hardware capabilities to run on travis
    ossia_add_test(ClockTest                 "${CMAKE_CURRENT_SOURCE_DIR}/Editor/ClockTest.cpp")

    # TODO : investigate why this one does not pass on CI
    ossia_add_test(ScenarioAlgoTest            "${CMAKE_CURRENT_SOURCE_DIR}/Editor/ScenarioAlgoTest.cpp")
    ossia_add_test(ScenarioTest                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/ScenarioTest.cpp")
  endif()

  ossia_add_test(CurveTest                   "${CMAKE_CURRENT_SOURCE_DIR}/Editor/CurveTest.cpp")
  ossia_add_test(CurveSegmentEmptyTest       "${CMAKE_CURRENT_SOURCE_DIR}/Editor/CurveSegment/CurveSegmentEmptyTest.cpp")
  ossia_add_test(CurveSegmentLinearTest      "${CMAKE_CURRENT_SOURCE_DIR}/Editor/CurveSegment/CurveSegmentLinearTest.cpp")
  ossia_add_test(CurveSegmentPowerTest       "${CMAKE_CURRENT_SOURCE_DIR}/Editor/CurveSegment/CurveSegmentPowerTest.cpp")
  ossia_add_test(DomainTest                  "${CMAKE_CURRENT_SOURCE_DIR}/Editor/DomainTest.cpp")
  ossia_add_test(ExpressionTest              "${CMAKE_CURRENT_SOURCE_DIR}/Editor/ExpressionTest.cpp")
  ossia_add_test(ExpressionAtomTest          "${CMAKE_CURRENT_SOURCE_DIR}/Editor/ExpressionAtomTest.cpp")
  ossia_add_test(ExpressionCompositionTest   "${CMAKE_CURRENT_SOURCE_DIR}/Editor/ExpressionCompositionTest.cpp")
  ossia_add_test(ExpressionNotTest           "${CMAKE_CURRENT_SOURCE_DIR}/Editor/ExpressionNotTest.cpp")
  ossia_add_test(ExpressionPulseTest         "${CMAKE_CURRENT_SOURCE_DIR}/Editor/ExpressionPulseTest.cpp")
  ossia_add_test(MapperTest                  "${CMAKE_CURRENT_SOURCE_DIR}/Editor/MapperTest.cpp")
  ossia_add_test(MessageTest                 "${CMAKE_CURRENT_SOURCE_DIR}/Editor/MessageTest.cpp")
  ossia_add_test(QuantificationTest          "${CMAKE_CURRENT_SOURCE_DIR}/Editor/QuantificationTest.cpp")
  ossia_add_test(StateTest                   "${CMAKE_CURRENT_SOURCE_DIR}/Editor/StateTest.cpp")
  ossia_add_test(TimeIntervalTest            "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TimeIntervalTest.cpp")
  ossia_add_test(TimeEventTest               "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TimeEventTest.cpp")
  ossia_add_test(TimeSyncTest                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TimeSyncTest.cpp")
  ossia_add_test(DataspaceMergeTest          "${CMAKE_CURRENT_SOURCE_DIR}/Editor/DataspaceMergeTest.cpp")
endif()

if(OSSIA_DATAFLOW)
  ossia_add_test(ExecPoolTest                "${CMAKE_CURRENT_SOURCE_DIR}/Dataflow/ExecPoolTest.cpp")
  ossia_add_test(ValuePortTest               "${CMAKE_CURRENT_SOURCE_DIR}/Dataflow/ValuePortTest.cpp")
  ossia_add_test(DataflowTest                "${CMAKE_CURRENT_SOURCE_DIR}/Dataflow/DataflowTest.cpp")
  ossia_add_test(TickMethodTest              "${CMAKE_CURRENT_SOURCE_DIR}/Dataflow/TickMethodTest.cpp")
  ossia_add_test(TokenRequestTest            "${CMAKE_CURRENT_SOURCE_DIR}/Dataflow/TokenRequestTest.cpp")
  ossia_add_test(SoundTest                   "${CMAKE_CURRENT_SOURCE_DIR}/Dataflow/SoundTest.cpp")
  if(TARGET rubberband AND TARGET samplerate)
    target_link_libraries(ossia_SoundTest PRIVATE rubberband samplerate)
  endif()
endif()

if(OSSIA_QML)
  # The following lines are used to display the QMLs in the project view of IDEs
  SET(QMLS
    "${CMAKE_CURRENT_SOURCE_DIR}/testdata/http/http_example.qml"
    "${CMAKE_CURRENT_SOURCE_DIR}/testdata/qml/TestDevice.qml"
    "${CMAKE_CURRENT_SOURCE_DIR}/testdata/qml/TestDevice2.qml"
    "${CMAKE_CURRENT_SOURCE_DIR}/testdata/serial/serial_example.qml"
    "${CMAKE_CURRENT_SOURCE_DIR}/testdata/websocket/ws_example.qml"
    "${CMAKE_CURRENT_SOURCE_DIR}/testdata/websocket/ws_icmc.qml"
  )
  add_custom_target(ossia_test_ui_qml SOURCES ${QMLS})

  if(OSSIA_QML_DEVICE)
    ossia_add_test(QtTest                  "${CMAKE_CURRENT_SOURCE_DIR}/Qt/QtDeviceTest.cpp")
    ossia_add_test(QmlTest                 "${CMAKE_CURRENT_SOURCE_DIR}/Qt/QmlDeviceTest.cpp")
    ossia_add_test(QmlApiTest              "${CMAKE_CURRENT_SOURCE_DIR}/Qt/QmlApiTest.cpp")
    ossia_add_test(QmlPresetTest           "${CMAKE_CURRENT_SOURCE_DIR}/Qt/QmlPresetTest.cpp")
    ossia_add_test(JSTest                  "${CMAKE_CURRENT_SOURCE_DIR}/Qt/JSTest.cpp")
  endif()

  if(OSSIA_PROTOCOL_WEBSOCKETS)
    ossia_add_test(WebSocketTest         "${CMAKE_CURRENT_SOURCE_DIR}/Network/WebSocketTest.cpp")
  endif()

  if(OSSIA_PROTOCOL_HTTP)
    ossia_add_test(HttpTest              "${CMAKE_CURRENT_SOURCE_DIR}/Network/HttpTest.cpp")
    ossia_add_test(HttpQMLTest              "${CMAKE_CURRENT_SOURCE_DIR}/Network/HttpQMLTest.cpp")
  endif()
endif()

if(OSSIA_PROTOCOL_OSCQUERY)
  # ossia_add_test(HttpRequestTest            "${CMAKE_CURRENT_SOURCE_DIR}/Network/HttpRequestTest.cpp")
  ossia_add_test(OSCQueryTest            "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCQueryTest.cpp")
  ossia_add_test(OSCQueryDeviceTest      "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCQueryDeviceTest.cpp")
  ossia_add_test(OSCQueryColorTest       "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCQueryColorTest.cpp")
  ossia_add_test(OSCQueryDenseTest       "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCQueryDenseTest.cpp")
  ossia_add_test(OSCQueryEchoThreadsTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCQueryEchoThreadsTest.cpp")
  if(OSSIA_CPP)
    ossia_add_test(OSCQueryTreeCallbackTest  "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCQueryTreeCallbackTest.cpp")
    ossia_add_test(OSCQueryValueCallbackTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCQueryValueCallbackTest.cpp")
  endif()
  ossia_add_test(MultiplexTest            "${CMAKE_CURRENT_SOURCE_DIR}/Network/MultiplexTest.cpp")
  ossia_add_test(NetworkThreadSafetyTest  "${CMAKE_CURRENT_SOURCE_DIR}/Network/NetworkThreadSafetyTest.cpp")
  ossia_add_test(OSCQueryRename "Network/OSCQuery_rename.cpp")

  # What the servers, the mirror and the multiplex do, against the OSCQuery
  # proposal; the files share Network/ReproCommon.hpp
  ossia_add_test(ReproHttpJsonTest   "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproHttpJsonTest.cpp")
  ossia_add_test(ReproWebSocketTest  "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproWebSocketTest.cpp")
  ossia_add_test(ReproBundlesTest    "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproBundlesTest.cpp")
  ossia_add_test(ReproServerStopTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproServerStopTest.cpp")
  ossia_add_test(ReproWsClientStopTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproWsClientStopTest.cpp")
  # The pings, the stop, the destruction and the reconnection of the WebSocket client
  ossia_add_test(WsClientLifeTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/WsClientLifeTest.cpp")
  # The WebSocket client socket of the QML protocols, without Qt
  if(NOT OSSIA_QT)
    ossia_add_test(WsClientQmlTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/WsClientQmlTest.cpp")
    target_include_directories(ossia_WsClientQmlTest BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Network/qt_stub")
  endif()
  # The answers to the HTTP reads of a subtree, built on a thread of their own
  ossia_add_test(HttpBuildApartTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/HttpBuildApartTest.cpp")
  # An HTTP exchange that takes longer than 30 s without a silence
  ossia_add_test(HttpSlowPeerTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/HttpSlowPeerTest.cpp")
  # Max-independent part of the getprotocols and getoscqclients of ossia.device
  ossia_add_test(DeviceProtocolsTest
      "${CMAKE_CURRENT_SOURCE_DIR}/Network/DeviceProtocolsTest.cpp;${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src/device_protocols.cpp")
  target_include_directories(ossia_DeviceProtocolsTest PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src")
  # Not under Windows: the test itself is POSIX (getifaddrs, raw sockets,
  # posix_spawnp of dns-sd and waitpid)
  if(OSSIA_DNSSD AND OSSIA_PROTOCOL_MINUIT AND NOT WIN32)
    # Announces on the local network for a few seconds
    ossia_add_test(ReproMdnsTest
        "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproMdnsTest.cpp;${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src/client_mirror.cpp")
    target_include_directories(ossia_ReproMdnsTest PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src")
  endif()
  # Skipped, not passed, where Bonjour is not installed
  if(OSSIA_DNSSD AND WIN32)
    ossia_add_test(ServusWindowsTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/ServusWindowsTest.cpp")
    set_tests_properties(ossia_target_ServusWindowsTest PROPERTIES SKIP_RETURN_CODE 4)
  endif()
  # A node or its parameter removed by the host while a client uses it
  ossia_add_test(RemoveWhileReadTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/RemoveWhileReadTest.cpp")
  # A LISTEN or IGNORE whose DATA is not a string, from any peer
  ossia_add_test(ReproListenDataTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproListenDataTest.cpp")
  # set_apply_access on the two servers, on and off
  ossia_add_test(OSCQueryAccessTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCQueryAccessTest.cpp")
  # The web pages the two servers answer, and set_allowed_origins
  ossia_add_test(OSCQueryOriginTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCQueryOriginTest.cpp")
  # set_osc_address_filter of the asio server, over UDP and WebSocket
  ossia_add_test(OSCAddressFilterTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCAddressFilterTest.cpp")
  # A bundle a client writes, relayed to the others in one, by the two servers
  ossia_add_test(OSCQueryRelayTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCQueryRelayTest.cpp")
  # The calls of functions: listened to, judged, and too many for a slow client
  ossia_add_test(OSCQueryCallsTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCQueryCallsTest.cpp")
  # A server given port 0 says the ports it took; with OSSIA_DNSSD, announces
  # on the local network for a few seconds
  ossia_add_test(OSCQueryPortZeroTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSCQueryPortZeroTest.cpp")
  # A TCP port has one server: a second one is told it is in use
  ossia_add_test(PortInUseTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/PortInUseTest.cpp")
  # libossia starts Winsock itself, when it is first used and not when it is
  # loaded: programs of their own, without the WSAStartup of the other tests.
  # A static libossia: with a DLL, the asio of the program itself starts it.
  if(MSVC AND OSSIA_STATIC)
    add_executable(ossia_WinsockTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/WinsockTest.cpp")
    target_compile_options(ossia_WinsockTest PRIVATE ${OSSIA_COMPILE_OPTIONS})
    target_link_libraries(ossia_WinsockTest PRIVATE ${OSSIA_LINK_OPTIONS} ossia)
    foreach(_use classic asio resolve websocket mirror context)
      add_test(NAME ossia_target_WinsockTest_${_use} COMMAND ossia_WinsockTest ${_use})
    endforeach()

    add_library(ossia_WinsockDll MODULE "${CMAKE_CURRENT_SOURCE_DIR}/Network/WinsockDll.cpp")
    target_compile_options(ossia_WinsockDll PRIVATE ${OSSIA_COMPILE_OPTIONS})
    target_link_libraries(ossia_WinsockDll PRIVATE ${OSSIA_LINK_OPTIONS} ossia)
    add_executable(ossia_WinsockDllTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/WinsockDllTest.cpp")
    add_dependencies(ossia_WinsockDllTest ossia_WinsockDll)
    foreach(_server asio classic)
      add_test(NAME ossia_target_WinsockDllTest_${_server}
               COMMAND ossia_WinsockDllTest $<TARGET_FILE:ossia_WinsockDll> ${_server})
    endforeach()
  endif()
  # The ossia-juce module, without a host
  if(OSSIA_JUCE)
    add_subdirectory(Juce)
  endif()
  # Not under Windows: the test itself is POSIX (raw sockets, getifaddrs,
  # posix_spawn and waitpid, files in /tmp)
  if(NOT WIN32)
    # Max-independent part of ossia.v8connector (ossia-max)
    ossia_add_test(V8ConnectorTest
        "${CMAKE_CURRENT_SOURCE_DIR}/Network/V8ConnectorTest.cpp;${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src/v8connector_branch.cpp;${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src/client_mirror.cpp;${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src/device_bundles.cpp")
    target_include_directories(ossia_V8ConnectorTest PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src")
  endif()
  # The client against a slow server: a burst of PATH_CHANGED, a large tree
  ossia_add_test(ReproLargeTreeTest
      "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproLargeTreeTest.cpp;${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src/client_mirror.cpp")
  target_include_directories(ossia_ReproLargeTreeTest PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src")
  if(WIN32)
    # GetExtendedTcpTable: the client's connections, counted without lsof
    target_link_libraries(ossia_ReproLargeTreeTest PUBLIC iphlpapi)
  endif()
  # set_max_tree_bytes of the client, and its tree read once HOST_INFO is
  ossia_add_test(MirrorTreeLimitTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/MirrorTreeLimitTest.cpp")
  if(WIN32)
    target_link_libraries(ossia_MirrorTreeLimitTest PUBLIC iphlpapi)
  endif()
  # What the client reads and removes: value answers, cancelled reads, read
  # errors, bulk refresh, sliced removals; ossia-max's change batch
  ossia_add_test(ReproMirrorReadsTest
      "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproMirrorReadsTest.cpp;${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src/client_mirror.cpp;${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src/change_batch.cpp")
  target_include_directories(ossia_ReproMirrorReadsTest PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src")
  # The value read again after a LISTEN, behind it on the WebSocket
  ossia_add_test(ReproListenReadTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproListenReadTest.cpp")
  # The UDP side of the mirror: one socket, port 0, the address it listens on
  ossia_add_test(ReproMirrorUdpTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproMirrorUdpTest.cpp")
  ossia_add_test(ReproMirrorListenAddressTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproMirrorListenAddressTest.cpp")
  # The OSC receiver of an OSC device and of the mirror past FD_SETSIZE
  # descriptors, and a receive loop that keeps failing. Not under Windows:
  # descriptors numbered past FD_SETSIZE are a POSIX matter, a socket there is
  # a handle and FD_SETSIZE counts sockets; the test opens /dev/null and
  # raises RLIMIT_NOFILE to get there.
  if(NOT WIN32)
    ossia_add_test(OSC_FdSetSizeTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/OSC_FdSetSizeTest.cpp")
  endif()
  # A number that is not finite written as null, with the flags of the
  # library and with -ffast-math
  ossia_add_test(ReproJsonNumberTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproJsonNumberTest.cpp")
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    ossia_add_test(ReproJsonNumberFastMathTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/ReproJsonNumberTest.cpp")
    target_compile_options(ossia_ReproJsonNumberFastMathTest PRIVATE -ffast-math)
  endif()
  # The frames of spec/frames, replayed against the two servers and the mirror.
  # The test reads spec/frames and tests/Network/SpecFramesKnown.json from the
  # root of the repository, where ctest runs it
  ossia_add_test(SpecFramesTest "${CMAKE_CURRENT_SOURCE_DIR}/Network/SpecFramesTest.cpp")
  set_tests_properties(ossia_target_SpecFramesTest PROPERTIES
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/..")
  # The mirror on the command line, to check it against another server
  add_executable(ossia_MirrorProbe "${CMAKE_CURRENT_SOURCE_DIR}/Network/MirrorProbe.cpp")
  target_compile_options(ossia_MirrorProbe PUBLIC ${OSSIA_COMPILE_OPTIONS})
  target_link_libraries(ossia_MirrorProbe PUBLIC ${OSSIA_LINK_OPTIONS} ossia)
  # The client against a large tree: a bench run by hand, not a ctest test.
  # Only under macOS: the bench reads its resident memory with task_info,
  # from <mach/mach.h>
  if(APPLE)
    add_executable(ossia_LargeTreeBench
        "${CMAKE_CURRENT_SOURCE_DIR}/Network/LargeTreeBench.cpp;${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src/client_mirror.cpp")
    target_compile_options(ossia_LargeTreeBench PUBLIC ${OSSIA_COMPILE_OPTIONS})
    target_include_directories(ossia_LargeTreeBench PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src")
    target_link_libraries(ossia_LargeTreeBench PUBLIC ${OSSIA_LINK_OPTIONS} ossia)
  endif()
endif()

if(OSSIA_PROTOCOL_MIDI)
  ossia_add_test(MIDITest             "${CMAKE_CURRENT_SOURCE_DIR}/Network/MIDITest.cpp")
endif()

if(OSSIA_PROTOCOL_MINUIT)
  ossia_add_test(MinuitTest             "${CMAKE_CURRENT_SOURCE_DIR}/Network/MinuitTest.cpp")
endif()

if(OSSIA_PROTOCOL_MINUIT AND OSSIA_DNSSD)
  # The listener of ossia-max as it is, against a stand-in for the Max API, with
  # the function that builds its devices (client_mirror.cpp, Max-independent)
  set(_minuit_listener_dir "${CMAKE_CURRENT_BINARY_DIR}/minuit_listener")
  foreach(_file ZeroconfMinuitListener.cpp ZeroconfMinuitListener.hpp client_mirror.hpp)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src/${_file}"
                   "${_minuit_listener_dir}/${_file}" COPYONLY)
  endforeach()
  ossia_add_test(ZeroconfMinuitListenerTest
      "${CMAKE_CURRENT_SOURCE_DIR}/Network/ZeroconfMinuitListenerTest.cpp;${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-max/src/client_mirror.cpp")
  target_include_directories(ossia_ZeroconfMinuitListenerTest PRIVATE
      "${_minuit_listener_dir}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Network/max_listener_stub")
endif()

if(OSSIA_PROTOCOL_PHIDGETS)
  ossia_add_test(PhidgetTest             "${CMAKE_CURRENT_SOURCE_DIR}/Network/PhidgetTest.cpp")
endif()

if(OSSIA_CPP)
  ossia_add_test(Cpp98Test               "${CMAKE_CURRENT_SOURCE_DIR}/CPP/CPP98.cpp")
endif()

if(OSSIA_C)
  ossia_add_test(devices_c  "${CMAKE_CURRENT_SOURCE_DIR}/C/unit-tests/unit-tests-devices.cpp")
  ossia_add_test(api_c      "${CMAKE_CURRENT_SOURCE_DIR}/C/unit-tests/unit-tests-c-api.cpp")
  # Apart: the reset frees every device of the C API, those the other cases leave too
  add_test(NAME ossia_target_api_c_reset_static COMMAND ossia_api_c "[reset-static]")
  add_test(NAME ossia_target_api_c_reset_and_free COMMAND ossia_api_c "[reset-and-free]")
  ossia_add_test(presets_c  "${CMAKE_CURRENT_SOURCE_DIR}/C/unit-tests/unit-tests-presets.cpp")
  if(OSSIA_PROTOCOL_OSCQUERY)
    ossia_add_test(network_c "${CMAKE_CURRENT_SOURCE_DIR}/C/unit-tests/unit-tests-c-network.cpp")
    # Apart: without an interface other than the loopback they are skipped, not passed
    add_test(NAME ossia_target_network_c_sender_address COMMAND ossia_network_c "[sender_address]")
    set_tests_properties(ossia_target_network_c_sender_address PROPERTIES SKIP_RETURN_CODE 4)
  endif()
endif()

### Benchmarks ###

if(OSSIA_BENCHMARKS)
  find_package(benchmark REQUIRED)
  function(ossia_add_bench TESTNAME TESTSRCS)
    add_executable(ossia_${TESTNAME} ${TESTSRCS})
    target_compile_options(ossia_${TESTNAME} PUBLIC ${OSSIA_COMPILE_OPTIONS})
    if(UNIX)
      target_compile_options(ossia_${TESTNAME} PUBLIC -O3 -march=native)
    endif()

    target_link_libraries(ossia_${TESTNAME} PUBLIC ${OSSIA_LINK_OPTIONS} ossia benchmark::benchmark Catch2::Catch2WithMain)

    # add_test(NAME ossia_target_${TESTNAME} COMMAND ossia_${TESTNAME})
  endFunction()

  if(OSSIA_DATAFLOW)
    if(TARGET ${QT_PREFIX}::Core)
      ossia_add_bench(GraphBenchmark              "${CMAKE_CURRENT_SOURCE_DIR}/Dataflow/GraphBenchmark.cpp")
      target_link_libraries(ossia_GraphBenchmark PRIVATE ${QT_PREFIX}::Core)
    endif()

    if(TARGET TBB::TBB)
      ossia_add_bench(TBBBenchmark                "${CMAKE_CURRENT_SOURCE_DIR}/Dataflow/TestTBB.cpp")
      target_link_libraries(TBBBenchmark PRIVATE TBB::TBB)
    endif()

    ossia_add_test(IntervalBenchmark            "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/IntervalBenchmark.cpp")
    ossia_add_bench(AutomationBenchmark         "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/AutomationBenchmark.cpp")
    ossia_add_bench(AutomationFloatBenchmark    "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/AutomationFloatBenchmark.cpp")
    ossia_add_bench(AutomationFloatDataBench    "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/AutomationFloatDataBench.cpp")
    ossia_add_bench(MappingGluttonBenchmark     "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/MappingGluttonBenchmark.cpp")
    ossia_add_bench(MappingStrictBenchmark      "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/MappingStrictBenchmark.cpp")
    ossia_add_bench(MappingStrictDataBenchmark  "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/MappingStrictDataBenchmark.cpp")
    ossia_add_bench(MappingGluttonDataBenchmark "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/MappingGluttonDataBenchmark.cpp")
    ossia_add_bench(MappingBenchmark            "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/MappingBenchmark.cpp")
    ossia_add_bench(MappingDataBenchmark        "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/MappingDataBenchmark.cpp")
    ossia_add_bench(OverallBenchmark            "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/OverallBenchmark.cpp")
    ossia_add_bench(CPPTFBenchmark              "${CMAKE_CURRENT_SOURCE_DIR}/Dataflow/TestCPPTF.cpp")
    ossia_add_bench(MixNSines                   "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/MixNSines.cpp")
  endif()

  ossia_add_bench(DeviceBenchmark             "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/DeviceBenchmark.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/Random.hpp")
  ossia_add_bench(DeviceBenchmark_Nsec_client "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/DeviceBenchmark_Nsec_client.cpp")
  ossia_add_bench(DeviceBenchmark_Nsec_server "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/DeviceBenchmark_Nsec_server.cpp")
  ossia_add_bench(DeviceBenchmark_client      "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks/DeviceBenchmark_client.cpp")
endif()

# A command to copy the test data.
if(MSVC)
  file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/testdata" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/Debug/")
  file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/testdata" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/Release/")
  file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/testdata" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/")

  file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-qt/Ossia" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/Debug/testdata/qml")
  file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-qt/Ossia" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/Release/testdata/qml")
  file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-qt/Ossia" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/testdata/qml")

  file(RENAME "${CMAKE_CURRENT_BINARY_DIR}/Debug/testdata/qml/Ossia/qmldir-testing" "${CMAKE_CURRENT_BINARY_DIR}/Debug/testdata/qml/Ossia/qmldir")
  file(RENAME "${CMAKE_CURRENT_BINARY_DIR}/Release/testdata/qml/Ossia/qmldir-testing" "${CMAKE_CURRENT_BINARY_DIR}/Release/testdata/qml/Ossia/qmldir")
  file(RENAME "${CMAKE_CURRENT_BINARY_DIR}/testdata/qml/Ossia/qmldir-testing" "${CMAKE_CURRENT_BINARY_DIR}/testdata/qml/Ossia/qmldir")
else()
  file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/testdata" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/")
  file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/../src/ossia-qt/Ossia" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/testdata/qml")

  file(RENAME "${CMAKE_CURRENT_BINARY_DIR}/testdata/qml/Ossia/qmldir-testing"
    "${CMAKE_CURRENT_BINARY_DIR}/testdata/qml/Ossia/qmldir")
endif()

include(CTest)
