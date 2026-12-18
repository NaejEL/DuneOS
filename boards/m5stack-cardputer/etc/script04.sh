# Board check for sh: subshells, background jobs and command words with a slash.
# Copy to /sd/bin and run:
#   script04.sh          the features
#   script04.sh deep     also the deepest path of sh's stack and heap
# It needs the 32 KiB pool a board with PSRAM lends sh (peak 11.5 KB of heap); the
# 8 KiB pool of the CardPuter holds a typed line, not this script (docs/dev, board checks).
# Prints one PASS or FAIL line per feature and exits 0 only when all pass; the
# last lines are `ps`, where sh's stack_used must stay under stack_size - 512.
F=0
ck() {
    if test "$1" = "$2"; then
        echo "PASS $3"
    else
        echo "FAIL $3 (got $1, want $2)"
        F=1
    fi
}

x=1
(x=2; ck $x 2 sub-sees-own)
ck $x 1 sub-var-isolated
(zz=5)
ck "$zz" "" sub-new-var-gone

d=$(pwd)
(cd /tmp)
ck $(pwd) $d sub-cwd-isolated

f() { echo a; }
(f() { echo b; })
ck $(f) a sub-func-isolated

(exit 3)
ck $? 3 sub-status
ck $( (echo in) ) in sub-in-subst

ls /bin > /tmp/s04 &
p=$!
test -n "$p"
ck $? 0 bg-pid
wait $p
ck $? 0 bg-wait
test -f /tmp/s04
ck $? 0 bg-redirect
rm /tmp/s04

ls /bin | wc -l > /tmp/s04 &
wait
ck $? 0 bg-pipeline
rm /tmp/s04

wait 99999
ck $? 127 wait-unknown
ck "$(jobs)" "" jobs-empty

/bin/ls /bin > /dev/null
ck $? 0 path-absolute
(cd /bin; ./ls /bin > /dev/null)
ck $? 0 path-relative
/bin/nope-nothing
ck $? 126 path-missing

deep() {
    for i in 1; do
        while test 1 = 1; do
            ls /bin | wc -l > /tmp/s04d &
            ls /bin > /dev/null
            wait
            break
        done
    done
}
f1() { deep; }
if test "$1" = deep; then
    f1
    ck $? 0 deepest-path
    rm /tmp/s04d
fi

if test $F = 0; then
    echo "ALL PASS"
fi
ps
exit $F
