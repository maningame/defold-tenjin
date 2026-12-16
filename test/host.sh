#!/usr/bin/env bash
# Host tests, no engine, no SDK and no network: the extension as a Lua module for Lua 5.1 and LuaJIT, with the
# engine, the Tenjin SDK and the network replaced by mocks (test/host_sdk.h, test/host/tenjin_host.cpp) running
# test/cases.lua, then under ASan and UBSan. The stand-in is Defold 1.14.2; one more build with TENJIN_HOST_LEGACY
# runs the cases on the extension declaration and app events of 1.14.1.
#
#   test/host.sh
#
# Needs g++, git, lua5.1 with headers (liblua5.1-0-dev). LuaJIT comes from LUAJIT_DIR (built src/luajit and
# headers) or is built in $WORK. Temporary files go to WORK (/var/tmp/tenjin-test by default).

set -e

cd "$(dirname "$0")/.."

WORK=${WORK:-/var/tmp/tenjin-test}
mkdir -p "$WORK"

if [ -z "$LUAJIT_DIR" ]; then
  LUAJIT_DIR=$WORK/luajit
  if [ ! -x "$LUAJIT_DIR/src/luajit" ]; then
    rm -rf "$LUAJIT_DIR"
    git clone -q --depth 1 -b v2.1 https://github.com/LuaJIT/LuaJIT.git "$LUAJIT_DIR"
    make -C "$LUAJIT_DIR" -j8 > /dev/null
  fi
fi
LUAJIT=$LUAJIT_DIR/src/luajit

FLAGS="-std=c++11 -Wall -Wextra -Werror -fno-exceptions -fno-rtti"
SANITIZE="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all"
SOURCES="tenjin/src/tenjin.cpp tenjin/src/s2s.cpp tenjin/src/storage_file.cpp test/host/tenjin_host.cpp"

build() { # build <dir> <Lua headers> [flags]: tenjin_host.so for that Lua
  local dir=$WORK/$1 headers=$2
  shift 2
  mkdir -p "$dir"
  g++ $FLAGS -O2 -fPIC -shared -DTENJIN_HOST -I test -I "$headers" "$@" $SOURCES -o "$dir/tenjin_host.so"
}
build lua51 /usr/include/lua5.1
build luajit "$LUAJIT_DIR/src"
build asan /usr/include/lua5.1 $SANITIZE
build legacy /usr/include/lua5.1 -DTENJIN_HOST_LEGACY

run() { # run <dir with tenjin_host.so> <interpreter...>
  local dir=$1
  shift
  rm -rf "$WORK/files"
  mkdir -p "$WORK/files"
  echo "== $*"
  LUA_PATH="./?.lua" LUA_CPATH="$WORK/$dir/?.so" "$@" test/host.lua "$WORK/files"
}
run lua51 lua5.1
run luajit "$LUAJIT"
run luajit "$LUAJIT" -joff
echo "== Defold 1.14.1 declaration and events"
run legacy lua5.1

echo "== ASan + UBSan, lua5.1"
asan=$(g++ -print-file-name=libasan.so)
ubsan=$(g++ -print-file-name=libubsan.so)
LD_PRELOAD="$asan $ubsan" ASAN_OPTIONS=detect_leaks=0 run asan lua5.1

echo "all host tests passed"
