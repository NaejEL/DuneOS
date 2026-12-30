# Shell scripting

The DuneOS shell runs a useful subset of `sh`. You can type it at the prompt or
put it in a file and run the file. There is no `fork()` on this hardware, so the
shell runs everything inside one interpreter; some things below are narrower than
on a desktop.

## What the shell understands

| You write | It does |
| --- | --- |
| `NAME=value`, `$NAME`, `${NAME}`, `$?` | variables and the last exit status |
| `'single'` and `"double"` quotes | quoting; double quotes expand variables |
| `a; b`, `a && b`, `a \|\| b` | sequencing and short-circuit |
| `if`, `elif`, `else`, `fi` | tests with `test` or `[ ... ]` |
| `for x in list; do ...; done`, `while ...; do ...; done` | loops, with `break` and `continue` |
| `$(command)`, `$((1 + 2))` | the output of a command; integer arithmetic |
| `case WORD in pat) ...;; esac` | pattern matching |
| `name() { ...; }` | functions |
| `$1` to `$9`, `$#`, `$@`, `shift` | the arguments of a function or script |
| `\` at the end of a line | continues the command on the next line |

## Positional parameters

Inside a function or a script, `$1` to `$9` are its arguments, `$#` is how many
there are, and `shift` drops the first one (`shift 2` drops two; asking for more
than there are leaves them alone and sets `$?` to 1). `"$@"` expands to every
argument, each one a separate word, even if it contains spaces. Unquoted `$@` is
one word per argument as well.

```text
$ greet() { echo "hello $1, you gave $# arguments"; }
$ greet Ada 'Grace Hopper'
hello Ada, you gave 2 arguments
```

## Functions

```text
name() {
    local count=0
    for f in "$@"; do count=$((count + 1)); done
    echo "$count files"
    return 3
}
```

- A function body runs in the same shell, so it can set variables the caller
  sees, unless you declare them `local`.
- `local x=1` makes `x` private to the function and the functions it calls; it
  disappears when the function returns. A function can use as many locals as the
  variable table has room for.
- `return N` ends the function with status `N` (0 to 255). With no number, it
  returns the status of the last command.
- A function can redirect its output (`f > /tmp/out`), be piped (`f | wc -l`) and
  be captured (`x=$(f)`). It cannot be started in the background with `&`.
- A function named like a built-in (`break`, `continue`, `exit`, `return`, `shift`,
  `local`, `source`, `.`, `set`) is refused. Other names shadow the command of the
  same name, including the apps in `/bin`.
- Up to 16 functions can exist at once, and their bodies share about 3 KB. Past
  either limit the shell prints `NAME: function table full` and keeps the earlier
  definitions.
- Functions defined at the prompt, or by `source`, stay until you reboot on a board
  without PSRAM, and last for one line on [the others](#the-two-kinds-of-boards). A
  script run by name leaves none behind.

## case

```text
case $file in
    *.txt|*.md) echo text ;;
    [0-9]*)     echo number ;;
    *)          echo other ;;
esac
```

Patterns use the same `*`, `?` and `[...]` as file globs. The first matching item
runs. A quoted pattern still matches as a pattern.

## Typing a block at the prompt

When what you typed is not complete yet, the shell shows `> ` and waits for the
rest, then runs it when the last closing word arrives (`fi`, `done`, `esac` or `}`):

```text
$ for i in 1 2 3
> do
>   echo $i
> done
1
2
3
```

Ctrl-C at `> ` throws the block away. A line ending in `\` continues on the next
one. The block and its nested blocks are limited to three levels deep and about
3 KB in all; past that the shell prints `shell: block too long` or a syntax error
and forgets it.

## Scripts

A script is a text file. Run one by its name, exactly as you run an app:

```text
$ backup.sh /sd/photos 'my folder'
$ ./backup.sh /sd/photos
```

The shell looks in the directories of `$PATH` (by default `/bin`, `/sd/bin`, `/sd/apps`), and a name with a slash
(`./backup.sh`, `/sd/work/backup.sh`) is used as written. The name must end in
`.sh`. A script can be at most 3071 bytes. Inside it, `$1` and the others are the
arguments you gave, `exit N` ends it with status `N`, and `return` does the same.
The script's status is the status of its last command (or the number it exited
with), so `$?` tells you how it went.

`source FILE [ARGUMENTS]` (or `. FILE`) runs a file the same way, from any path.

Scripting runs on a stack of its own, so nesting has a limit: functions, scripts
and `$(...)` together can be three levels deep. `source` and scripts by name do
not nest inside each other, and `$(...)` nests twice. One level deeper, the shell
prints `shell: nested too deep` and stops that command with status 1.

## Subshells

`( list )` runs the list in a subshell: the variables, functions, working directory and `exit`
it makes are its own, and `$?` afterwards is the list's status.

```text
$ x=1; (x=2; cd /tmp; echo $x); echo $x; pwd
2
1
/sd
```

A subshell is not concurrent: it runs to its end before the next statement, and counts as one of
the three nesting levels. In a pipeline it can only be the first stage. The CardPuter and the
M5Stack Core have no subshells, see [the two kinds of boards](#the-two-kinds-of-boards).

## Background jobs

[The shell](shell.md#run-something-in-the-background) explains `&`, `jobs` and `wait`. In a script:

```text
sleep 5 &
first=$!
sleep 8 &
wait $first
echo "the first one ended with $?"
wait
```

- `$!` is the process number of the last job. `wait` waits for every job; `wait %1` or `wait PID` for
  one, and sets `$?` to its status, or to 127 when there is no such job.
- Only an app can be a job. `script.sh &`, `f &`, `( ... ) &`, a word of the shell with `&` and
  `a && b &` print a message and start nothing.
- `ls | wc -l > /tmp/count &` makes a job of a whole pipeline, on a board with PSRAM only.
- In a script on such a board, a job cannot have a `2>`.
- On a board with PSRAM, a script, or a line that the interpreter runs, waits for its jobs before it
  ends. So the prompt does not come back until they are done. Start a long-lived program from a script
  with [`start-stop-daemon`](../../apps/system/bin/start-stop-daemon/README.md).
- There is no `fg`, `bg`, Ctrl-Z, `kill %1` nor `trap`.

## Pipes and redirections into /tmp

A pipe of two to four commands of `/bin` (`dmesg | grep wifi`, `cat file | wc -c`) streams:
the commands run at the same time and each one's output feeds the next through a small
buffer, so such a pipe has no size limit and uses no `/tmp`.

Pipes that mix in a shell word (`echo hi | wc`), a command named by a variable or a
`$(...)`, a `<` or `>` in the middle, or more than four stages work another way: each stage
runs to the end and passes its data through a scratch file in `/tmp`, which lives in RAM.
On a board without PSRAM, such as the CardPuter, the size of such a pipe is capped by the
free RAM, about 24 KB there. A pipe that does not fit prints
`shell: write to redirection target failed (/tmp full?)`, the later commands are not
started, and the scratch file is removed, so the shell keeps working.

A `cmd > /tmp/file` or `cmd >> /tmp/file` that runs out of memory is cleaned up the same
way: `>` removes the partial file (`shell: /tmp/file removed (out of memory)`), and `>>`
cuts the file back to the size it had before. A redirection to the SD card or to `/data`
behaves like on a desktop: a partial file stays.

Without `2>`, the error output of a command reaches the console even when `>` or a pipe
takes its standard output, so a failing `ls /nonexistent | wc -l` still shows its message.

## echo

`echo [-neE] [WORD...]` follows the `ash` rules. `-n` drops the final newline, `-e` turns
backslash escapes on (`\\ \a \b \c \f \n \r \t \v \0NNN`; `\c` stops the output), `-E` turns them
off again (the default). Anything that is not made only of `n`, `e` and `E` after the dash, such as
`-x`, is printed as a word.

## Redirections

| You write | It does |
| --- | --- |
| `cmd > f`, `cmd >> f`, `cmd < f` | standard output to a file, appended, or standard input from a file |
| `cmd 2> f`, `cmd 2>> f` | the error output of the command to a file |
| `cmd > f 2>&1` | both outputs to the file |
| `cmd 2>&1 > f` | errors stay where standard output was, output goes to the file |
| `cmd 1> f`, `1>> f`, `0< f` | the same as `>`, `>>`, `<` |

Any other file descriptor number (`3>`, `4<`, `2>&3`) is refused with
`shell: unsupported redirection '3>'`, status 2, and nothing runs. Error messages of the `/bin`
commands go to the error output, so `ls /nonexistent > /tmp/o` still prints the error on the console
and leaves `/tmp/o` empty. The messages of a built-in (`cd:`, `test:`) stay on the console.

## Environment

`PATH` lists the directories searched for a command, separated by `:`. It defaults to
`/bin:/sd/bin:/sd/apps`. `HOME` defaults to `/`, and `cd` with no argument goes there.
`export NAME=value` (or `export NAME` for a variable already set) hands the variable to the apps the
shell starts, `unset NAME` removes it, and `env` lists what apps will inherit.

```text
$ export X=7
$ sh -c 'echo $X'
7
```

## Exit statuses

| Status | Meaning |
| --- | --- |
| 0 | success (`grep`: a line matched; `ping`: a reply came) |
| 1 | the command ran and failed: an operand could not be read, `grep` matched nothing, `ping` had no reply, a usage error of a command other than `grep` and `test` |
| 2 | `grep` and `test`: usage error or unreadable file; the shell: a refused redirection, too many words |
| 126 | the app could not start |
| 127 | command not found |
| 128 + N | signal N ended the command: 130 Ctrl-C, 132, 136 and 139 a crash, 134 `abort`, 137 `kill -9` or an app that no longer answers |
| 143 | the command was stopped by `kill` |

`test` and `[` return 2 on an unknown operator or a missing `]`. They also understand `!`, `-s`
(not empty), `-r`, `-w` and `-x` (`-r` is true for any file that exists, since every file is readable; `-w` and `-x` need the write
or execute mode bit, which the file systems here report themselves, so the answer is not a check
of who is asking).
`exit N` ends the shell or script with status N.

Nothing is cut silently: a command line of more words than the shell holds, a `for` list that does not
fit, a glob with too many matches, or an app given more arguments than it can take, stops with
`shell: too many words (max N)` (status 2) or `<command>: too many arguments` (status 1).

## The two kinds of boards

- **With PSRAM** (the T-Embed, the Guition board), the shell runs simple lines itself and gives the others
  (`if`, `for`, `$(...)`, `( ... )`, a `.sh` file) to a separate program,
  [`sh`](../../apps/system/bin/sh/README.md). The variables and the `cd` of such a line stay for the next one,
  but its functions do not: put functions in a script. A script run by its name keeps everything to itself:
  the variables it sets and the folder it goes to are gone when it ends. `source FILE` keeps them. When `sh` is not
  installed, such a line prints `sh: command not found` (127).
- **Without PSRAM** (the CardPuter, the M5Stack Core), the shell runs scripts itself. Functions you define at the prompt
  stay, and so do the variables a script sets. There is no `sh` command, no `( ... )`, and a pipeline cannot be a job.

## What is different from a desktop shell

- Word splitting happens only for `"$@"` and the words of `for`; `$VAR` is a single
  word.
- Command lines and statements are limited to about 255 characters.
- At most three jobs, and `exit` ends them. `nohup` and `setsid` do not exist: use `start-stop-daemon`.
- `cmd &; next` is accepted, where Linux reports a syntax error.

A runnable example is `tests/board/scripts/script01.sh` in the DuneOS source tree: copy it to
`/sd/bin` and type `script01.sh a 'b c'`; every line it prints starts with `PASS`.
