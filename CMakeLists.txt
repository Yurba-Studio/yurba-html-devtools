cmake_minimum_required(VERSION 3.28)
project(YurbaHTML-DevTools LANGUAGES C CXX)
if(NOT COMMAND yurba_require)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../YurbaHTML/cmake/YurbaCommon.cmake)
        include(${CMAKE_CURRENT_SOURCE_DIR}/../YurbaHTML/cmake/YurbaCommon.cmake)
    else()
        set(YURBA_GIT_BASE https://github.com/Yurba-Studio CACHE STRING "Where the Yurba projects not in YURBA_WORKSPACE are downloaded from")
        set(YURBA_GIT_TAG main CACHE STRING "The branch or tag of a downloaded Yurba project whose yurba_require names no TAG")
        include(FetchContent)
        FetchContent_Declare(YurbaHTML GIT_REPOSITORY ${YURBA_GIT_BASE}/yurba-html.git GIT_TAG ${YURBA_GIT_TAG}
            GIT_SHALLOW TRUE SOURCE_SUBDIR _none)
        FetchContent_MakeAvailable(YurbaHTML)
        include(${yurbahtml_SOURCE_DIR}/cmake/YurbaCommon.cmake)
    endif()
endif()
yurba_require(YurbaHTML-Net)

set(YN_DT_FRONTEND ${CMAKE_CURRENT_SOURCE_DIR}/frontend/devtools.html)
set(YN_DT_STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/frontend/strings.js)
set(YN_DT_FRONTEND_CPP ${CMAKE_CURRENT_BINARY_DIR}/devtools_frontend.cpp)
add_custom_command(OUTPUT ${YN_DT_FRONTEND_CPP}
    COMMAND ${CMAKE_COMMAND} -DIN=${YN_DT_FRONTEND} -DSTRINGS=${YN_DT_STRINGS} -DOUT=${YN_DT_FRONTEND_CPP} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake
    DEPENDS ${YN_DT_FRONTEND} ${YN_DT_STRINGS} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake
    COMMENT "Building the devtools page into the library")

add_library(yurba-html-devtools STATIC
    src/devtools.cpp
    src/dom.cpp
    src/styles.cpp
    src/resources.cpp
    src/overlay.cpp
    src/net_log.cpp
    src/automation.cpp
    src/remote.cpp
    ${YN_DT_FRONTEND_CPP}
)
# PUBLIC: devtools.h includes their headers
target_include_directories(yurba-html-devtools PUBLIC include PRIVATE src)
target_compile_definitions(yurba-html-devtools PRIVATE
    _WIN32_WINNT=0x0A00 WINVER=0x0A00 _CRT_SECURE_NO_WARNINGS NOMINMAX _USE_MATH_DEFINES)
target_compile_options(yurba-html-devtools PRIVATE /utf-8 /wd4996)
target_link_libraries(yurba-html-devtools PUBLIC yurba-html yurba-html-js yurba-html-net yurba-display-draw yurba-display-image)
yurba_standard(yurba-html-devtools 23)

yurba_export(yurba-html-devtools)
