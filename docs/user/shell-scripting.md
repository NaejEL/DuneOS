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
- Functions defined at the prompt, or by `source`, stay until you reboot. A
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
with), so `$?` tells you how it went. Variables a script sets stay set afterwards.

`source FILE [ARGUMENTS]` (or `. FILE`) runs a file the same way, from any path.

Scripting runs on a stack of its own, so nesting has a limit: functions, scripts
and `$(...)` together can be three levels deep. `source` and scripts by name do
not nest inside each other, and `$(...)` nests twice. One level deeper, the shell
prints `shell: nested too deep` and stops that command with status 1.

## Subshells and background jobs

`( list )` runs the list in a subshell: the variables, functions, working directory and `exit`
it makes are its own, and `$?` afterwards is the list's status.

```text
$ x=1; (x=2; cd /tmp; echo $x); echo $x; pwd
2
1
/sd
```

A subshell is not concurrent: it runs to its end before the next statement, in the same `sh`,
and counts as one of the three nesting levels. In a pipeline it can only be the first stage.
`cmd &` starts an external command or pipeline as a job, `$!` is its pid, `jobs` lists the jobs and
`wait [%N|PID]` waits for them. The next section has the rules.

## Jobs in full

A line with `&` anywhere but at the end of one plain command (a pipeline, a redirect,
`a & b`, a `wait` after it) is run by `/bin/sh`, which starts the command or the pipeline
of up to four commands as a **job**, returns at once and prints `[1] <pid>`. `$!` holds
the pid of the last job. At most three jobs run at a time; a fourth prints
`shell: too many jobs`.

A job lives as long as the line that started it: `sh` waits for the jobs of a line before
it ends. So `wait` has to be on the same line, and `wait %1` typed on the next line finds
no job.

```text
$ ls /sd/photos | wc -l > /tmp/count & wait %1; cat /tmp/count
```

- A job's output appears on the console while the line is waiting. Redirect it (`> file`)
  to keep it quiet. When a job ends, `[1] Done ...` (or `[1] Exit N ...`) is printed.
- `wait` waits for every job; `wait %1` or `wait PID` for one, and sets `$?` to its
  status (127 for an unknown job). Ctrl-C stops the whole line, jobs included, and `$?` is 130.
- Jobs are children of `sh`, so they stop with it. A job cannot be a shell word, a
  function, a script or a `( ... )` group: those print
  `shell: only an external command or pipeline can run in the background` (status 1).

A single plain `cmd &` is different: it starts the app in the background and returns at once
with `[bg] cmd`, and `ps` lists it. See [The shell](shell.md#run-something-in-the-background).

## Pipes and redirections into /tmp

A pipe of two to four commands of `/bin` (`klog | grep wifi`, `cat file | wc -c`) streams:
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
and leaves `/tmp/o` empty. The messages of a built-in (`cd:`, `test:`) stay on the console, and `2>`
within a line that `/bin/sh` runs is refused for a background job.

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
| 127 | command not found |
| 143 | the command was stopped by `kill` |

`test` and `[` return 2 on an unknown operator or a missing `]`. They also understand `!`, `-s`
(not empty), `-r`, `-w` and `-x` (`-r` is true for any file that exists, since every file is readable; `-w` and `-x` need the write
or execute mode bit, which the file systems here report themselves, so the answer is not a check
of who is asking).
`exit N` ends the shell or script with status N.

Nothing is cut silently: a command line of more words than the shell holds, a `for` list that does not
fit, a glob with too many matches, or an app given more arguments than it can take, stops with
`shell: too many words (max N)` (status 2) or `<command>: too many arguments` (status 1).

## What is different from a desktop shell

- On a board with PSRAM (the T-Embed) the shell is a line runner: a line you type that needs the
  interpreter (`if`, `for`, `$(...)`, `( ... )`, a `.sh` file, `&` in a list) is run by `/bin/sh`.
  Its variables and `cd` stay for the next line; its functions last for that line only, so put
  functions in a script, and a script run by name is a subshell: the variables it sets, the
  functions it defines and the directory it changes to are gone when it ends. `source FILE` keeps
  them. A board without PSRAM (the CardPuter) has no `/bin/sh`: its shell
  runs scripts itself, functions and a script's variables persist, and `( ... )` and a `&` after a
  pipeline are not available there. `cmd &`, `jobs`, `wait` and `$!` work on both kinds of board.
- `sh FILE [ARGS]` and `sh -c TEXT` run a file or text directly. Without `sh` installed a line that
  needs it prints `sh: command not found` (127).
- A command word with a `/` runs an app by path: `./tool`, `../y/tool`, `/sd/apps/tool`
  (`.dap` is added), on every board. A path that does not exist prints `NAME: not found` (127).
- Word splitting happens only for `"$@"` and the words of `for`; `$VAR` is a single
  word.
- Command lines and statements are limited to about 255 characters.
- Only an external command or pipeline runs in the background: `script.sh &`, `f &`, `( ... ) &`,
  a builtin with `&` and `a && b &` are refused with a message. There is no `fg`, `bg`,
  Ctrl-Z or `kill %N`: a task cannot be suspended at an arbitrary point.
- A subshell runs in the same task, so it is not concurrent and `trap` does not exist.

Where jobs differ from BusyBox `ash`:

- `exit` ends the jobs of the shell, where `ash` leaves them running: the shell reads a job's
  output, and the system stops the children of an app that ends. Use
  `start-stop-daemon -S -b -x PATH [-- ARGS]` for a program that must outlive the shell.
- At most three jobs per shell: the system holds eight child records in all.
- `sh` waits for the jobs of its text before it ends, so a script or a list on a board with PSRAM
  holds the prompt until they finish. Start a long-lived program from a script with
  `start-stop-daemon`.
- `cmd &; next` is accepted, where Linux reports a syntax error: `dbt shell` types its commands
  that way.
- `nohup` and `setsid` do not exist: DuneOS has no `exec`, so the pid they would report would be
  that of a program that has already ended.

A runnable example is `boards/m5stack-cardputer/etc/script01.sh`: copy it to
`/sd/bin` and run `script01.sh a 'b c'`; every line it prints starts with `PASS`.
