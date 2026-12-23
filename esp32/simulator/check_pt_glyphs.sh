#!/bin/bash
# Every Portuguese text on the S3 1.8 has its letters: no boxes for "ç" or "ã". Builds build-pt.
cd "$(dirname "$0")"
cmake -S . -B build-pt -G Ninja -DCMAKE_BUILD_TYPE=Release -DMUSE_SIM_PT_BR=ON -DMUSE_SIM_EMOJI=ON -DMUSE_SIM_FACE=ON -DFETCHCONTENT_BASE_DIR=$PWD/build/_deps >/dev/null && cmake --build build-pt --parallel --target muse_simulator 2>&1 | grep -E "error|FAILED|undefined|warning:"
D=$(mktemp -d); bad=0
run(){ printf 'wifi=connected\nble=connected\npaired=true\nbattery=72\nusb=false\ndeveloper=true\n%b\nadvance=900\nglyphs=1\n' "$2" > $D/s.txt
 MUSE_SIM_BOARD=s3-18 SDL_VIDEODRIVER=dummy ./build-pt/muse_simulator --headless --scenario $D/s.txt --screenshot $D/x.ppm > $D/o 2>&1; r=$?
 echo "$1: exit $r $(grep -c '@glyphs no' $D/o)"; grep '@glyphs no' $D/o | sort -u | head -${N:-8}; [ $r = 0 ] || { bad=1; grep '@glyphs' $D/o >/dev/null || tail -1 $D/o; }; }
for p in settings settings/{wifi,muse,ble,sound,display,battery,talk,about,developer,passcode,tests,appearance,avatar}; do run $p "page=$p"; done
run caption "face=speaking\ncaption=Às 7h, café: ação, avó, pôr, útil, você, “ótimo” – 29°C, 1º… 😀"
run read "speaker=false\nface=speaking\ncaption=Às 7h, café: ação, avó, pôr, útil, você, “ótimo” – 29°C, 1º… 😀"
for f in idle thinking listening; do run "face $f" "face=$f"; done
run no-wifi "wifi=off"
exit $bad
