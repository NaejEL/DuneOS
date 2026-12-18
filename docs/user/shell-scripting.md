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
$ run backup.sh /sd/photos
```

The shell looks in `/bin`, then `/sd/bin`, then `/sd/apps`, and a name with a slash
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
`wait [%N|PID]` waits for them. [Running apps](running-apps.md#jobs-jobs-wait) describes jobs in full.
`boards/m5stack-cardputer/etc/script04.sh` checks all of it on a board.

## What is different from a desktop shell

- On a board with PSRAM (the T-Embed) the shell is a line runner: a line you type that needs the
  interpreter (`if`, `for`, `$(...)`, `( ... )`, a `.sh` file, `&` in a list) is run by `/bin/sh`.
  Its variables and `cd` stay for the next line; its functions last for that line only, so put
  functions in a script, and a script run by name is a subshell: the variables it sets, the
  functions it defines and the directory it changes to are gone when it ends. `source FILE` keeps
  them. On a board without PSRAM (the CardPuter) the shell runs all of that itself, functions
  and a script's variables persist, and only `( ... )`, `jobs`, `wait`, `$!` and a `&` that is
  not the end of one plain command (and a script that uses them) go to `/bin/sh`.
- `sh FILE [ARGS]` and `sh -c TEXT` run a file or text directly. Without `sh` installed a line that
  needs it prints `sh: command not found` (127).
- A command word with a `/` runs an app by path: `./tool`, `../y/tool`, `/sd/apps/tool`
  (`.dap` is added).
- Word splitting happens only for `"$@"` and the words of `for`; `$VAR` is a single
  word.
- Command lines and statements are limited to about 255 characters.
- Only an external command or pipeline runs in the background: `script.sh &`, `f &`, `( ... ) &`
  and a builtin with `&` are refused. There is no `fg`, `bg` or `kill %N`.
- A subshell runs in the same task, so it is not concurrent and `trap` does not exist.

A runnable example is `boards/m5stack-cardputer/etc/script01.sh`: copy it to
`/sd/bin` and run `script01.sh a 'b c'`; every line it prints starts with `PASS`.
