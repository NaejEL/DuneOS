# Board check for the shell's script features. Copy to /sd/bin and run:
#   script01.sh a 'b c'
# Prints one PASS or FAIL line per feature and exits 0 only when all pass.
F=0
ck() {
    if test "$1" = "$2"; then
        echo "PASS $3"
    else
        echo "FAIL $3 (got $1, want $2)"
        F=1
    fi
}

ck "$#" 2 params-count
ck "$1" a params-first
ck "$2" "b c" params-quoted
n=0
for w in "$@"; do n=$((n+1)); done
ck $n 2 params-at

shift
ck "$#:$1" "1:b c" shift

add() { local t=$(($1+$2)); return $t; }
t=keep
add 2 3
ck $? 5 func-return
ck $t keep func-local

hello() { echo "hi $1"; }
ck "$(hello you)" "hi you" func-capture
hello x > /tmp/s01.txt
ck "$(cat /tmp/s01.txt)" "hi x" func-redirect

kind() {
    case $1 in
        *.txt|*.md) echo text ;;
        [0-9]) echo digit ;;
        *) echo other ;;
    esac
}
ck $(kind a.txt) text case-glob
ck $(kind 7) digit case-class
ck $(kind zz) other case-default

ck "$(echo x \
y)" "x y" continuation
rm /tmp/s01.txt

deep() { echo ok; }
ck "$(deep)" ok nest-capture

if test $F = 0; then echo "ALL PASS"; fi
exit $F
