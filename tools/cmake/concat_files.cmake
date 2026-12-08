# Joins files into one (cmake -DOUT=<file> -DFILES=<a|b|c> -P concat_files.cmake). Used for iw2view's source text (CMakeLists.txt).
string(REPLACE "|" ";" files "${FILES}")
set(text "")
foreach(f IN LISTS files)
  file(READ "${f}" part)
  string(APPEND text "${part}")
endforeach()
file(WRITE "${OUT}" "${text}")
