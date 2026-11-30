#!/bin/bash
# Reconfigure, then build only the objects of .cpp files changed since step 1's base.
B=~/lumen-build/android-arm64/gen4
cd ~/lumen-mr
cmake -S source/gen4 -B $B > ~/lumen-build/gen4-config.log 2>&1 || { tail -30 ~/lumen-build/gen4-config.log; exit 1; }
objs=""
for f in $(git diff --name-only 4294bbe HEAD -- '*.cpp'); do
  rel=${f#source/gen4/}
  o=$(ninja -C $B -t targets all 2>/dev/null | grep -o "^[^:]*${rel}\.o" | head -1)
  [ -n "$o" ] && objs="$objs $o" || echo "no object for $rel"
done
echo "objects: $(echo $objs | wc -w)"
ninja -C $B -k 0 -j ${JOBS:-2} $objs > ~/lumen-build/changed.log 2>&1
echo "rc=$?"
grep -E " error:|FAILED:" ~/lumen-build/changed.log | sed "s|$HOME/lumen-mr/||" | head -80
