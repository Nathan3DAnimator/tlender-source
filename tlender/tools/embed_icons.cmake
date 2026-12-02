# cmake -DDIR=<folder of .svg> -DOUT=<file.inc> -DPACK=<code> -P embed_icons.cmake
# Writes every <NAME>.svg of DIR as bytes and a table { "NAME", text, length } ending in { NULL }, for src/icon_pack.c
# (the icon packs of the interface profiles, plan item MI7).
file(GLOB FILES "${DIR}/*.svg")
list(SORT FILES)
set(BODY "")
set(TABLE "")
set(I 0)
foreach(F ${FILES})
    get_filename_component(N ${F} NAME_WE)
    file(READ "${F}" HEX HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," BYTES "${HEX}")
    string(REGEX REPLACE "((0x[0-9a-f][0-9a-f],){32})" "\\1\n" BYTES "${BYTES}")
    string(APPEND BODY "static const unsigned char PACK_${PACK}_${I}[] = {\n${BYTES}0x00};\n")
    string(APPEND TABLE "    { \"${N}\", (const char*)PACK_${PACK}_${I}, sizeof PACK_${PACK}_${I} - 1 },\n")
    math(EXPR I "${I}+1")
endforeach()
file(WRITE "${OUT}" "${BODY}static const IconPackFile PACK_${PACK}[] = {\n${TABLE}    { NULL, NULL, 0 }\n};\n")
