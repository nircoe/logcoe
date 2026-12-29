function(logcoe_fetch_testcoe)
    if(TARGET testcoe)
        message(STATUS "[logcoe] testcoe already available, skipping fetch")
        return()
    endif()

    message(STATUS "[logcoe] Fetching testcoe from source...")

    # CMake 3.24 and newer warn about URL downloads without this policy
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()

    FetchContent_Declare(
        testcoe
        URL https://github.com/nircoe/testcoe/archive/refs/tags/v0.4.0.tar.gz
        URL_HASH SHA256=5b83afe5f8577ad43aeb1c9fd28a837a7ac2c915de5fe5e6e3fe08866b77c816
    )
    FetchContent_MakeAvailable(testcoe)
endfunction()
