# cmake -DIN=<file.spv> -DOUT=<file.inc> -P spv_to_inc.cmake
# Writes a SPIR-V binary (little-endian words) as the C initializer list glslc's -mfmt=c gives: {0x07230203,...}.
file(READ "${IN}" HEX HEX)
string(REGEX REPLACE "(..)(..)(..)(..)" "0x\\4\\3\\2\\1," WORDS "${HEX}")
string(REGEX REPLACE "((0x........,)(0x........,)(0x........,)(0x........,))" "\\1\n" WORDS "${WORDS}")
string(REGEX REPLACE ",\n?$" "" WORDS "${WORDS}")
file(WRITE "${OUT}" "{${WORDS}}\n")
