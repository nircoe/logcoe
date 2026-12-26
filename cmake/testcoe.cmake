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
        URL https://github.com/nircoe/testcoe/archive/refs/tags/v0.3.0.tar.gz
        URL_HASH SHA256=5dfc2af4a32ffb2fa42413c457523c144bc81c8e5c38ee54235a0d41e2adc692
    )
    FetchContent_MakeAvailable(testcoe)
endfunction()
