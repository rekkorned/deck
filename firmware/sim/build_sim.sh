#!/bin/sh
# Builds the desktop simulators (needs gcc/g++). Usage: sh build_sim.sh && ./sim out && ./widgets_test ../../widgets out
set -e
mkdir -p obj
for f in ../lib/lua/src/*.c; do gcc -O2 -w -c "$f" -o "obj/$(basename "$f").o"; done
SRC="platform_sim.cpp ../src/gfx/*.cpp ../src/ui/ui.cpp ../src/wallpaper/wallpaper.cpp ../src/widgets/widgets.cpp ../src/widgets/ljson.cpp obj/*.o"
g++ -O2 -std=c++17 -I../src -I../lib/lua/src sim.cpp $SRC -o sim
g++ -O2 -std=c++17 -I../src -I../lib/lua/src widgets_test.cpp $SRC -o widgets_test
