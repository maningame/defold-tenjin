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
# Side by side: each build is one g++ call
pids=
build lua51 /usr/include/lua5.1 & pids="$pids $!"
build luajit "$LUAJIT_DIR/src" & pids="$pids $!"
build asan /usr/include/lua5.1 $SANITIZE & pids="$pids $!"
build legacy /usr/include/lua5.1 -DTENJIN_HOST_LEGACY & pids="$pids $!"
for pid in $pids; do wait "$pid"; done

# One case needs a locale with a decimal comma; systems without it get one built here
if command -v localedef > /dev/null && [ -f /usr/share/i18n/locales/de_DE ]; then
  mkdir -p "$WORK/locale"
  [ -d "$WORK/locale/de_DE.utf8" ] || localedef -i de_DE -f UTF-8 "$WORK/locale/de_DE.utf8"
  export LOCPATH=$WORK/locale
fi

run() { # run <name> <dir with tenjin_host.so> <interpreter...>
  local name=$1 dir=$2
  shift 2
  chmod -R u+rwx "$WORK/files-$name" 2> /dev/null || true
  rm -rf "$WORK/files-$name"
  mkdir -p "$WORK/files-$name"
  echo "== $name"
  LUA_PATH="./?.lua" LUA_CPATH="$WORK/$dir/?.so" "$@" test/host.lua "$WORK/files-$name"
}

run "Lua 5.1" lua51 lua5.1
run "LuaJIT" luajit "$LUAJIT"
run "LuaJIT, JIT off" luajit "$LUAJIT" -joff
run "Defold 1.14.1 declaration and events" legacy lua5.1

asan=$(g++ -print-file-name=libasan.so)
ubsan=$(g++ -print-file-name=libubsan.so)
LD_PRELOAD="$asan $ubsan" ASAN_OPTIONS=detect_leaks=0 run "ASan + UBSan" asan lua5.1

echo "all host tests passed"
