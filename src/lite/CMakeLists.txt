# WinShunLite: file search only. The wscore engine (index, pinyin, content
# search) with a plain Win32 box: no Qt Gui, no QML, so the process stays
# small. Index chunks spill into mapped files (IndexService::Options::
# indexPrivateBudget) instead of private memory.
qt_add_executable(WinShunLite WIN32
    main.cpp
    LiteApp.h LiteApp.cpp
    LiteSettings.h LiteSettings.cpp
    LiteQuery.h LiteQuery.cpp
    LiteWindow.h LiteWindow.cpp LiteTheme.h LiteBackdrop.h LiteBackdrop.cpp
    LiteInlineEdit.h LiteInlineEdit.cpp
    LitePreview.h LitePreview.cpp
    ${PROJECT_SOURCE_DIR}/resources/sampan.rc)
target_link_libraries(WinShunLite PRIVATE wscore Qt6::Core gdi32 user32 comctl32 shell32 dbghelp imm32 msimg32 dwmapi windowscodecs) # msimg32: TransparentBlt for the baked help page; dwmapi: the real material; windowscodecs: WIC for the preview card
target_include_directories(WinShunLite PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/resources) # resources: the .rc finds app-lite.ico beside itself
set_target_properties(WinShunLite PROPERTIES WIN32_EXECUTABLE ON OUTPUT_NAME Sampan)

# liteprobe: console harness — the query parser on its own (--parse), or one
# content search against an index folder with LiteApp's options, to isolate
# engine vs UI problems.
add_executable(liteprobe probe.cpp LiteQuery.h LiteQuery.cpp)
target_link_libraries(liteprobe PRIVATE wscore Qt6::Core)
target_include_directories(liteprobe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(liteprobe PROPERTIES AUTOMOC OFF)

# wsab: the search regression gate — loads a snapshot with no crawler and no
# volumes, runs a fixed list of queries, writes the totals, the engine's time
# and the ranked paths. The same snapshot twice, diffed: what a change to the
# search moved, and what it bought.
add_executable(wsab abbench.cpp)
target_link_libraries(wsab PRIVATE wscore Qt6::Core)
target_include_directories(wsab PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(wsab PROPERTIES AUTOMOC OFF)
