add_executable(logcoe_tests
    main.cpp
    $<$<NOT:${logcoe_is_stripped}>:logcoe_tests.cpp>
    $<$<NOT:${logcoe_is_stripped}>:logcoe_thread_tests.cpp>
    $<$<NOT:${logcoe_is_stripped}>:logcoe_error_handling_tests.cpp>
    $<$<NOT:${logcoe_is_stripped}>:logcoe_logger_tests.cpp>
    $<${logcoe_is_stripped}:logcoe_strip_tests.cpp>
)

target_link_libraries(logcoe_tests
    PRIVATE
        logcoe
        testcoe
)

target_include_directories(logcoe_tests
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
)

logcoe_enable_strict_warnings(logcoe_tests)
logcoe_enable_static_mingw_runtime(logcoe_tests)

add_custom_target(run_logcoe_tests
    COMMAND logcoe_tests
    DEPENDS logcoe_tests
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)
