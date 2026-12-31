#!/bin/sh
# Runs against a private copy of Panel.h and a fresh document.
set -eu
compiler=$1
src=$2
url=http://127.0.0.1:$3
cp "$src/Panel.h" Panel.h
./server "$compiler" "$PWD/Panel.h" &
pid=$!
trap 'kill "$pid" 2>/dev/null || true' EXIT
get() { curl --max-time 3 -fsS "$url/$1"; }
post() { curl --max-time 5 -fsS "$url/$1" -H "Origin: $url" -H "X-Wire-Version: $2" --data-binary "$3"; }
wait_for() {
    for attempt in $(seq 1 80); do
        kill -0 "$pid"
        if get status 2>/dev/null | grep -q "$1"; then return; fi
        sleep 0.15
    done
    get status
    exit 1
}
wait_for Watching
get panel.json >initial
grep -q '"position":{"x":475,"y":213}' initial
grep -q '"scale":120.5' initial
sed 's/"scale":120.50*/"scale":120.0/' initial >rounded
post panel.json 1 @rounded >integerScale
sed 's/"scale":120.0*/"scale":120.5/' integerScale >fraction
post panel.json 1 @fraction | cmp - initial
get panel.json | sed 's/"x":475/"x":483/' >edit1
post panel.json 1 @edit1 >saved
grep -q '"x":483' saved
echo 'invalid declaration' >>Panel.h
wait_for 'error:'
get panel.json | cmp - saved
sed 's/"x":483/"x":491/' saved >edit2
post panel.json 1 @edit2 >saved2
grep -q '"x":491' saved2
sed 's/range(60, 900)/range(60, 480)/' "$src/Panel.h" >Panel.h
wait_for Ready
if post activate 1 '' 2>/dev/null; then exit 1; fi
wait_for rejected
get panel.json | cmp - saved2
sed '/SC::String label;/a\
    [[wire::id(9), wire::range(0, 360)]] int rotation = 10;
' "$src/Panel.h" >Panel.h
wait_for Ready
post activate 1 ''
get panel.json >migrated
grep -q '"rotation":10' migrated
sed 's/"rotation":10,//g' migrated | cmp - saved2
if post panel.json 1 @edit1 2>/dev/null; then exit 1; fi
sed 's/"rotation":10/"rotation":47/' migrated >edit3
post panel.json 2 @edit3 >saved3
grep -q '"rotation":47' saved3
cp "$src/Panel.h" Panel.h
wait_for Ready
if post activate 2 '' 2>/dev/null; then exit 1; fi
get panel.json | cmp - saved3
echo " - PASS: compile failure, edits during failure, range rejection, migration, stale edit and destructive removal"
