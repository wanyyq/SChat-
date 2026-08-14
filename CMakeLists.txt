cmake_minimum_required(VERSION 3.16)
project(schat CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# ---- resource embedder tool ----
add_executable(embed_tool tools/embed.cpp)

set(RES_FILES
  "/=${CMAKE_CURRENT_SOURCE_DIR}/page/index.html"
  "/app.js=${CMAKE_CURRENT_SOURCE_DIR}/page/app.js"
  "/style.css=${CMAKE_CURRENT_SOURCE_DIR}/page/style.css"
  "/sound.mp3=${CMAKE_CURRENT_SOURCE_DIR}/page/sound.mp3"
  "/resources/tailwindcss.min.js=${CMAKE_CURRENT_SOURCE_DIR}/page/resources/tailwindcss.min.js"
  "/resources/lucide.min.js=${CMAKE_CURRENT_SOURCE_DIR}/page/resources/lucide.min.js"
  "/resources/gsap.min.js=${CMAKE_CURRENT_SOURCE_DIR}/page/resources/gsap.min.js"
  "/resources/google_sans_flex.woff=${CMAKE_CURRENT_SOURCE_DIR}/page/resources/google_sans_flex.woff"
)

set(RES_DEPS
  ${CMAKE_CURRENT_SOURCE_DIR}/page/index.html
  ${CMAKE_CURRENT_SOURCE_DIR}/page/app.js
  ${CMAKE_CURRENT_SOURCE_DIR}/page/style.css
  ${CMAKE_CURRENT_SOURCE_DIR}/page/sound.mp3
  ${CMAKE_CURRENT_SOURCE_DIR}/page/resources/tailwindcss.min.js
  ${CMAKE_CURRENT_SOURCE_DIR}/page/resources/lucide.min.js
  ${CMAKE_CURRENT_SOURCE_DIR}/page/resources/gsap.min.js
  ${CMAKE_CURRENT_SOURCE_DIR}/page/resources/google_sans_flex.woff
)

add_custom_command(
  OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/res.cpp ${CMAKE_CURRENT_BINARY_DIR}/generated/res.h
  COMMAND $<TARGET_FILE:embed_tool> ${CMAKE_CURRENT_BINARY_DIR}/generated/res.cpp ${CMAKE_CURRENT_BINARY_DIR}/generated/res.h ${RES_FILES}
  DEPENDS embed_tool ${RES_DEPS}
  COMMENT "Embedding page resources"
)

add_library(schat_res STATIC ${CMAKE_CURRENT_BINARY_DIR}/generated/res.cpp)
target_include_directories(schat_res PUBLIC ${CMAKE_CURRENT_BINARY_DIR}/generated)

# ---- sqlite ----
add_library(schat_sqlite STATIC third_party/sqlite/sqlite3.c)
target_compile_definitions(schat_sqlite PRIVATE
  SQLITE_THREADSAFE=1
  SQLITE_OMIT_LOAD_EXTENSION
  SQLITE_OMIT_DEPRECATED
  SQLITE_OMIT_SHARED_CACHE
  SQLITE_OMIT_TRACE
  SQLITE_OMIT_GET_TABLE
  SQLITE_OMIT_AUTHORIZATION
  SQLITE_OMIT_PROGRESS_CALLBACK
  SQLITE_OMIT_AUTOMATIC_INDEX
)
if(MINGW)
  target_compile_options(schat_sqlite PRIVATE -Os -ffunction-sections -fdata-sections)
elseif(MSVC)
  target_compile_options(schat_sqlite PRIVATE /O1 /Gy)
endif()

# ---- main app ----
add_executable(schat
  src/main.cpp
  src/util.cpp
  src/json.cpp
  src/net.cpp
  src/db.cpp
  src/app.cpp
)
target_include_directories(schat PRIVATE src third_party/sqlite)
target_link_libraries(schat PRIVATE schat_res schat_sqlite)

if(MINGW)
  target_compile_options(schat PRIVATE
    -Os -s -fno-rtti -fno-exceptions -ffunction-sections -fdata-sections -fexec-charset=UTF-8 -Wall -Wextra -Wno-unused-parameter
  )
  target_link_options(schat PRIVATE -s -static -Wl,--gc-sections -Wl,--stack=1048576)
  target_link_libraries(schat PRIVATE ws2_32 bcrypt iphlpapi)
elseif(MSVC)
  target_compile_options(schat PRIVATE /O1 /GL /GS- /Gy /EHsc)
  target_link_options(schat PRIVATE /LTCG /OPT:REF /OPT:ICF)
  target_link_libraries(schat PRIVATE ws2_32 bcrypt iphlpapi)
endif()

# copy to project root next to data/
add_custom_command(TARGET schat POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:schat> ${CMAKE_CURRENT_SOURCE_DIR}/schat.exe
  COMMENT "copied schat.exe to project root"
)
