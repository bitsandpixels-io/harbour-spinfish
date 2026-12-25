cmake_minimum_required(VERSION 3.16)

find_package(Qt5 COMPONENTS Test REQUIRED)

add_executable(tst_smoke
    tst_smoke.cpp
)

target_link_libraries(tst_smoke PRIVATE
    harbour_ma_core
    Qt5::Test
)

add_test(NAME tst_smoke COMMAND tst_smoke)
set_tests_properties(tst_smoke PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=minimal"
)

add_executable(tst_maclient
    tst_maclient.cpp
)

target_link_libraries(tst_maclient PRIVATE
    harbour_ma_core
    Qt5::Test
)

add_test(NAME tst_maclient COMMAND tst_maclient)
set_tests_properties(tst_maclient PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=minimal"
)

add_executable(tst_models
    tst_models.cpp
)

target_link_libraries(tst_models PRIVATE
    harbour_ma_core
    Qt5::Test
)

add_test(NAME tst_models COMMAND tst_models)
set_tests_properties(tst_models PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=minimal"
)

foreach(_test_name tst_clocksync tst_jitterbuffer tst_audiodecoder tst_noise tst_platform tst_webrtc tst_debug)
    add_executable(${_test_name}
        ${_test_name}.cpp
    )
    target_link_libraries(${_test_name} PRIVATE
        harbour_ma_core
        Qt5::Test
    )
    add_test(NAME ${_test_name} COMMAND ${_test_name})
    set_tests_properties(${_test_name} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=minimal"
    )
endforeach()
