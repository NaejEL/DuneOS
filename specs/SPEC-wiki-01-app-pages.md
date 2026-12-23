# SPEC — WIKI-01: every app and command has its own page, and the wiki builds the catalogue

Status: APPROVED (owner 2026-12-23 for the organisation; the decisions below override every line of this spec that says otherwise)
Blocking questions: none
Files scope: specs/SPEC-wiki-01-app-pages.md, docs/**, mkdocs.yml, tools/wiki/**, apps/**/README.md, sdk/**/*.md, sdk/led/include/duneos/led.h, sdk/led/include/duneos/led_fx.h, lib/ledfx/NOTICE.md, tools/dbt/tests/**, tests/host/test_led_perceptual.c, tests/host/test_led_snippet.c, tests/board/led-m5.yaml, tests/board/ledstrip.yaml, .github/workflows/docs.yml, .github/workflows/ci.yml, CLAUDE.md, CONTRIBUTING.md, README.md, CHANGELOG.md, ROADMAP.md, project/roadmap/**, .knowledge/**
Delivered when: the verifier approves AC1-AC18, CI is green, and the owner has read the pages on a phone. Host only, no board run.
Verified: factory-run-20261223-183600

## Owner decisions (2026-12-23), they win over the rest of this file

1. **Nothing is asked of an app's author beyond the page itself.** No new field in `duneos.yaml` (`doc_category` is refused), no `library.yaml`, no `description` or `category` added to a manifest for the wiki's sake, no header in the README. `tools/dbt/manifest.py`, `tools/dbt/builder.py`, every `duneos.yaml` and `sdk/*/library.yaml` are out of the Files scope.
2. **The catalogue line is the first sentence of the README**, the one that says what the app is for. It is written once, on the page, and read from there. A manifest `description` is not used.
3. **The group comes from what exists.** A folder under `apps/system/bin/` is a command: all commands are in one group, "Commands", sorted by name with a row of letters, as Linux's section 1. Any other app is in the group of the `category` its manifest already declares for the launcher, else "Other", as in the launcher.
4. **SDK libraries:** one flat index sorted by name, first sentence of each README. No subjects to declare.
5. Search also finds an app by the words of its page, which replaces the search on the declared description in AC11.
6. **`run` disappears from the shell** (SHELL-RUN-01, separate): an app is started by its name wherever it is installed, and in the background with `&`, as on Linux. Write every page that way and do not document `run`. Q3 stays: this work does not wait for it, but it is not merged before it, so that no page is wrong.
7. The commands' Linux names come with factory/linux-02; write each page so that it moves with its folder.
8. AC2, AC3, AC4, AC8, AC10, AC13 and section 2 to 4 are read with these rules: AC3 tests the first-sentence rule and the group rule; the errors of AC4 are a README without a first sentence, two pages with the same name, a dead link and a guide missing from the menu; in AC13 nothing about a manifest changes, so the SHA-256 comparison is trivially the same and only needs `i2c`, `snake`, `bala`.

## Context

**The complaint (owner, 2026-12-23).** The wiki is unreadable because it is badly organised. Every change appended its details to shared pages: `docs/user/running-apps.md` carried 13 lines of `i2c` options. "What will it be the day we have thousands of apps?" The owner refused two answers: word-count or paragraph-length rules, and any CI test that polices prose.

**Starting point.** Branch `docs/readable-wiki`, `24e5277c`, from main `06809dff`. A first pass rewrote `docs/user/{running-apps,shell,commands,subghz,the-launcher}.md`, added `docs/user/commands/{i2c,gpio}.md` and regrouped the menu. `i2c.md`, `shell.md` and `subghz.md` are the models of tone: plain words, example first, one subject per page.

**Checked in the tree:**

- **A README beside an app is inert.**
  - `dbt` compiles `*.c` and `src/*.c` (`builder.py:380`) and finds apps by `duneos.yaml` (`manifest.py`, `find_apps`). It ships only what `data:` names; no app's `data:` matches a README.
  - Experiment: a README in every non-fixture app folder and every `sdk/*/`, plus the moves below. `app.elf` was byte-identical for `i2c`, `snake` and `i2cscope`.
  - In the full pytest run, 6 of 4299 tests failed. All 6 follow a moved page or the menu; none objects to the files themselves.
- **`description` is free, `category` is not.** `description` is in `DBT_ONLY_FIELDS` (`builder.py:188`) and is dropped before embedding. `category` is embedded: adding it to `i2c` changed the ELF. The seven launcher categories (`manifest.py`, `_CATEGORIES`) also have no place for "files" or "text".
- **What is declared today.** Of the 38 commands in `apps/system/bin`, only `edit` and `sh` have a `description`, and none has a `category`. Every user app listed below has a `description`; `bqinfo` and `bqprov` have no `category`.
- **mkdocs 1.6.1 can do it with an in-repo hook and no new dependency.** A prototype used `on_files` with `File.generated(..., inclusion=NOT_IN_NAV)`, plus link rewriting in `on_page_markdown`. The strict build passed, pages outside the menu were silent, and they were indexed for search.
- **Scale, measured with 1000 fake apps in 8 categories** (on a loaded PC):

  | | Today plus 2 app pages | Plus 1000 fake apps |
  | --- | --- | --- |
  | Strict build | 23 s | 53 s |
  | `search_index.json` | 808 KB (244 KB gzip) | 3.1 MB (298 KB gzip) |
  | Site | 7.6 MB | 54 MB |
  | Side menu HTML, 4 pages compared | reference | identical |

- **Pull requests never build the wiki.** `docs.yml` runs only on a push to main, so today "CI green" says nothing about the pages.
- **`!!!` and `???` boxes are mkdocs syntax.** GitHub shows them as raw text.

**Known errors in the pages today**, to fix when writing:

1. `running-apps.md` and `shell.md` show `$ snake`. A typed name is searched in `$PATH` only, `/bin:/sd/bin` by default (`shell_cmds.c:98`, `bin_path`). An app in `/sd/apps` needs `run snake`, because only `run` also searches `/sd/apps` (`shell_run_path.h:16`).
2. `shell.md` says `$?` = 2 means "not used correctly". Most commands return 1 for that. `grep`, `test`, `i2c`, `iw`, `ifconfig` and `sd` return 2.
3. `shell.md`, "Jobs": the prompt does not come back while a pipeline job runs. The interpreter waits for the jobs of its line (`jobs_finish`), so `wait %1` typed on the next line finds no job. Only a single plain `cmd &` returns at once.
4. `gpio get` sets the pin to input before reading it (`gpio.c`). Say so.
5. `docs/index.md` says the ABI is "currently v7"; `abi.h:132` says 18. Do not state the number on that page.
6. `logs` with no argument lists the logs. The current table omits it.

## Scope

### 1. A page beside the code

- `README.md` in the folder that holds the app's `duneos.yaml` is that app's page. Order: title, what it is for, an example, then the options.
- An app may split a long page into other `.md` files in the same folder. They are reached from the README and add no catalogue line.
- An app with no README is not listed. Tests, fixtures, benchmarks, boot helpers and alternative console shells get none.
- **Format.** Plain Markdown that reads the same on GitHub: no `!!!`, `???` or tabs (use `> **Warning:** ...`), no HTML needed to understand the page, images optional. This keeps a later on-device `man` possible.

### 2. One place for each fact shown in the catalogue

- One-line description: `description` in `duneos.yaml`. Add it to the 36 commands that lack it.
- Category: a new optional field `doc_category` in `duneos.yaml`, else `category`. `doc_category` is dbt-only (known in `manifest.py`, dropped by `DBT_ONLY_FIELDS`), so it never reaches a `.dap`. Every command, `bqinfo` and `bqprov` declare it.
- The title and sentence of each category live in one file under `tools/wiki/`. A new app does not touch it; only a new category adds a row.

| Commands (`doc_category`) | Members |
| --- | --- |
| files | ls cat head tail edit cp mv rm mkdir touch find df du |
| text | grep sed wc |
| programs | ps kill stop start restart services sh |
| network | ping iw ifconfig |
| board | free battery klog logs reboot shot usbmode sd fwupd, plus the apps bqinfo and bqprov |
| electronics | gpio i2c input |

| Apps (`category`, already declared) | Members with a page now |
| --- | --- |
| radio | subghz infrared tvbgone |
| nfc | nfc nfc_bridge |
| wifi | wifi wifiscan |
| tools | bala leds radar tone waves i2cscope |
| games | snake tetris |
| utilities | files drview audio_player |
| system | settings g_shell gfx_demo |

**61 pages now:** 38 commands and 23 apps. A simple command needs 10 to 20 lines. The shell's built-in words (`cd`, `pwd`, `echo`, `run`, `jobs`...) have no folder and stay in `docs/user/shell.md`.

### 3. The catalogue

- **Landing page:** categories only, each with its sentence and its number of apps. Empty categories are hidden.
- **Category page:** one line per app, name linked, description beside it.
- **Large category:** above 30 apps, the generator groups the lines by first letter and puts a row of letters at the top. It stays one page, so an app stays three clicks from home. Nobody decides anything.
- **App page:** starts with "Apps and commands > Category", both linked. Its address is `apps/<name>/` and does not change with the category.
- **Search:** app pages are indexed, with the words of the declared description. Category pages are left out of the index so they do not compete with the apps.
- **Links:** a relative link or image in a page works on GitHub as written. The generator turns it into the wiki page when there is one, and into the GitHub address for any other repo file.
- **Errors that fail the strict build, naming the file:** a page whose manifest has no description or no category, an unknown category, two pages with the same name, a link to a file that does not exist, a guide missing from the menu.

### 4. SDK libraries, same mechanism

- `sdk/<area>/README.md` is the library's page. `sdk/<area>/library.yaml` gives its `category` and `description`; `dbt` does not read it.
- One menu entry, "SDK libraries", leads to an index by subject. Library pages carry the same breadcrumb.
- In this spec the nine existing pages move as they are, with `!!!` boxes converted and links fixed. Rewriting them, and dissolving `the-sdk.md`, is WIKI-02.

### 5. The menu

Two levels at most, collapsed until opened on a phone and on a PC. App and library pages never appear in it. Labels may be adjusted; the structure may not.

| Entry | Pages |
| --- | --- |
| Home | index |
| **Apps and commands** | generated catalogue |
| Install | What is DuneOS, Flash from your browser, Flash from your PC |
| Use | The launcher, Running apps, The SD card, Copying files over USB, Deploying apps from your PC, The shell, Shell scripting |
| Write an app | Writing an app, App manifest, The SDK, The ABI, POSIX conformance, Network interfaces, Writing a launcher front |
| **SDK libraries** | generated index |
| Build and release | dbt overview, Build and flash, System images and profiles, Testing and gates, Screenshots, Releasing |
| Port a board | Adding a board, Adding a driver, Adding an architecture, Companion firmware |
| Kernel | Architecture, Kernel/userspace boundary, Kernel internals, Internal RAM, App code in PSRAM, Network memory, SD card administration, USB file transfer (MTP), USB mass storage, Contributing |

The home page also links the catalogue directly, near the top.

### 6. Where every existing page goes

| Page | Destination |
| --- | --- |
| `docs/index.md`; `docs/user/{what-is-duneos,web-flash,flashing,the-launcher,running-apps,usb-file-transfer,deploying,shell,shell-scripting}.md` | stay, guides |
| `docs/user/sd-card.md` | split: the guide keeps the Settings panel, app data and failed writes; "The `sd` command" goes to `apps/system/bin/sd/` |
| `docs/user/commands.md` | removed, replaced by the catalogue; each row goes to its command's page |
| `docs/user/commands/i2c.md`, `docs/user/commands/gpio.md` | `apps/system/bin/i2c/`, `apps/system/bin/gpio/` |
| `docs/user/editing-text.md`, `docs/user/companion-firmware.md` | `apps/system/bin/edit/`, `apps/system/bin/fwupd/` |
| `docs/user/{subghz,infrared,nfc,bala}.md` | `apps/user/<same name>/` |
| `docs/user/led-strip.md` | `apps/user/leds/` |
| `docs/dev/sdk/graphics.md`, `ui-toolkit.md`, `input-intents.md` | `sdk/display/`, `sdk/ui/`, `sdk/input/` |
| `docs/dev/sdk/sensors-battery.md`, `imu.md` | `sdk/sensor/README.md`, `sdk/sensor/imu.md` (linked from the README) |
| `docs/dev/sdk/control.md`, `motor.md`, `led.md`, `http-server.md` | `sdk/control/`, `sdk/motor/`, `sdk/led/`, `sdk/net/` |
| `docs/dev/sdk/app-manifest.md` | stays, guide; gains the `doc_category` and `description` rows |
| `docs/dev/screenshots.md` | stays; its "On the board" usage goes to `apps/system/bin/shot/` |
| `docs/dev/the-sdk.md` | stays; dissolved by WIKI-02 |
| `docs/dev/{kernel-internals,network-memory}.md`, `docs/dev/dbt/system-images.md` | stay; reorganised by WIKI-03 |
| every other `docs/dev/**` page | stays, guide |
| `docs/adr/**` and the files in `exclude_docs` | unchanged, not published |

Old addresses break. No redirects: only the owner uses the site.

### 7. Facts the first pass dropped, and where they go

Source: `git show 06809dff:docs/user/running-apps.md` and `:docs/user/the-launcher.md`. The builder checks each one against the code and completes this list in this file for any other fact it drops.

| Fact | Goes to |
| --- | --- |
| `i2c`: addresses 0x08-0x77, `watch` output format and defaults, `-w16` byte order | `i2c` page |
| `klog`: size of the ring, "ring kept from previous boot" | `klog` page |
| `iw join --temp` refuses a secured network and does not retry; `ifconfig wlan0 down` blocks scans and joins | `iw`, `ifconfig` pages |
| `kill`: stays down for a restarting service, no signals, "already running" just after | `kill` page |
| `ls` prints one entry per line; `wc` columns | `ls`, `wc` pages |
| Sub-GHz: file names, frequency steps, spectrum spans, 2 s hold, Info contents | `subghz` page |
| Settings: brightness steps, wheel direction, hold times, what "board" means | `settings` page |
| Taking and naming a screen capture | `shot` page |
| Lookup order, running by path, keys typed ahead, "cannot pass arguments" | `shell.md` |
| Jobs in full, pipe limits, partial files, `source` nesting | `shell-scripting.md` |
| Command-line tools go in the card's `bin` folder | `running-apps.md` |
| Wallpaper of another size, missing file or card; boot logo from the card | `the-launcher.md` |
| `/tmp/.exec_args` is shared, so a background app reads its arguments at start | `writing-an-app.md` |
| 8 KiB kept for the arguments file; the time a stop takes | already in `kernel-internals.md`; confirm |
| Nominal Sub-GHz protocol timings | already in `the-sdk.md` |
| Translucent bars, icon and wallpaper caches | `sdk/ui/README.md` |
| WiFi gives back its memory when nothing needs the radio | `ifconfig` page |
| A program that catches `SIGINT` or `SIGTERM` runs its handler before the one-second forced stop | `shell.md`, "Stop a command" |
| Icons from an old version keep solid corners; "a fast spin does not lag" | nowhere: a past migration, and a promise nobody can use |
| `g_shell` "with an on-screen keyboard" | nowhere unless the code proves it: its manifest requires a keyboard |

### 8. The rule, written down

CLAUDE.md ("Keep the docs in sync") and CONTRIBUTING.md say, in a few lines each:

- an app's or command's usage goes in its own README, and its one-line description and category in its `duneos.yaml`;
- a library's API goes in `sdk/<area>/README.md`;
- a guide stays in `docs/` and has a menu entry;
- internals go to a developer page; IDs, phases and board runs to ROADMAP, specs, ADRs and CHANGELOG;
- documentation never enters a `.dap` or the flash image.

CONTRIBUTING.md (and `docs/dev/contributing.md`, which mirrors it) adds the strict wiki build to the checks for a change that touches a page.

### 9. CI

- `docs.yml` also triggers on the Markdown and images in `apps/` and `sdk/`, on `apps/**/duneos.yaml`, `sdk/*/library.yaml` and `tools/wiki/**`.
- `ci.yml` gains a job that installs `docs/requirements.txt` and runs `mkdocs build --strict` on pull requests, with no deployment.

### 10. How branches in flight land

After this merges, each branch merges main. Git follows the moved SDK pages by itself. `docs/user/commands.md` and other removed pages conflict: take main's deletion and move the text. The strict build refuses a page left in `docs/` without a menu entry.

| Branch | What moves where |
| --- | --- |
| factory/linux-04 | graphics and sensors edits follow into `sdk/display`, `sdk/sensor`; `the-sdk`, `kernel-internals`, `abi` stay put |
| factory/linux-02 | each row of its `commands.md` goes to that command's README; the README moves with a renamed command (`edit` to `nano`, `logs` to `logread`, `input` to `evtest`, `fwupd` to `fwupdmgr`); "Names that went away" and shared conventions go to `shell.md` |
| factory/net-svc-01 | `docs/dev/reference/` pages go beside their program: `dnsmasq`, `hostapd`, `hostapd_cli`, `wget`; `interfaces` beside `networking`, linked from `ifup` and `ifdown`; `access-point.md` is a guide under Use, `serving-the-network.md` under Write an app |
| factory/linux-03 | same rule for `ntpd`, `syslogd`, `telnetd`, `wpa_supplicant`, `kb_iomatrix`; it adds the category "services" |

### 11. The two specs that follow

- **WIKI-02, the SDK.**
  - Split `the-sdk.md`: `libdune/README.md` with one page each for files, memory, threads, time, processes, environment and signals; `sdk/ir` and `sdk/radio` pages; a guide "SPI and serial devices".
  - Reorganise by subject: `sdk/ui` (theme, wallpaper, widgets, text entry), `sdk/display` (drawing, images, backlight), `sdk/led` (start, effects, reference, strips and ring, performance), `sdk/sensor` (battery, radar, IMU).
  - Write the missing pages: app, audio, game, i2c, image, log, nfc, proto, re.
- **WIKI-03, kernel and images.**
  - `kernel-internals.md` by subject: boot, running apps, crashes and watchdogs, logs, devices and `/tmp`, screen, launch memory. Its two how-tos move to `abi.md` and `adding-an-architecture.md`.
  - `network-memory.md`: what the network costs, declaring it, tuning; the M5Stack Core figures on their own page.
  - `system-images.md`: writing a profile, what goes on flash and card, size and RAM gates, recovery images.

## Acceptance criteria

- [ ] AC1 — `mkdocs build --strict` passes with `docs/requirements.txt` unchanged. The generator is an in-repo `hooks:` file, and the build log has no "not included in the nav" message.
- [ ] AC2 — Adding an app touches nothing shared. In a temporary copy, adding only `apps/user/zz_demo/{duneos.yaml,README.md}` makes a page, a line in its category, a count one higher and a search entry.
- [ ] AC3 — One source for the text. In a temporary copy, changing `description` changes the catalogue line; changing `doc_category` moves the app; `doc_category` wins over `category`. A pytest test on the generator's functions covers this without mkdocs installed.
- [ ] AC4 — Each error listed in section 3 makes the strict build fail and names the file. The verifier provokes all six in a temporary copy.
- [ ] AC5 — Links work on both sides. Every relative link and image in `apps/**` and `sdk/**` pages names a tracked file (GitHub side), and the strict build passes with anchors checked (`validation: anchors: warn`). The verifier opens one page with an image and one link to a `.c` file on each side.
- [ ] AC6 — Format: no line starting with `!!!`, `???` or `===` in any page under `apps/` or `sdk/`. One check by the verifier, not a CI test.
- [ ] AC7 — The built menu has the entries, order and nesting of section 5, and holds no app, command or library page.
- [ ] AC8 — The catalogue has the levels of section 3. The landing page lists categories with sentence and count, and no app. A category of 30 apps is a plain list; one of 31 has letter groups and a working row of letters. Pytest covers both.
- [ ] AC9 — Every app and library page shows the breadcrumb, and both links work at 390 px width.
- [ ] AC10 — "SDK libraries" lists by subject the eight libraries that have a page (display, ui, input, sensor, control, motor, led, net), and `docs/dev/sdk/` holds only `app-manifest.md`.
- [ ] AC11 — In the built site, searching `subghz`, `i2c` and `kill` gives that app's page first. `ringtones` finds `audio_player`, and `chronogram` or `timing` finds `waves`.
- [ ] AC12 — Scale test in a temporary directory, never committed: 1000 generated apps in at least 5 categories, one category above 100. The strict build passes, and the menu HTML is identical to the menu with today's apps on the home page, one guide and one app page. Build time and the size of `search_index.json` (raw and gzip) are written in the verification record. At 390 px the verifier reaches a named fake app from the home page in at most three clicks, without the menu or the search; scrolling does not count.
- [ ] AC13 — 0 B on the device.
  - For `i2c`, `snake`, `bala` and `nfc`, `dbt build` for a board that builds them gives the same SHA-256 with and without the page.
  - All 61 apps, each built where it can be, have the same SHA-256 on the merge base and on the branch.
  - A pytest test asserts that `doc_category` and `description` are absent from the embedded manifest.
  - Evidence for `bala` (round 2): it cannot be built here (it needs the `m5stack-core` board in `.duneos_board`, which nobody may change). Against `24e5277c` (the commit before this work) the only files this work changed outside Markdown, tests and the generator are `sdk/led/include/duneos/led.h` (one comment line) and `sdk/led/include/duneos/led_fx.h` (two comment lines), each changed one line for one line, so no line number moves and the compiled bytes are identical by construction.
  - No file under `docs/`, no README and no `library.yaml` appears in the staging of `cardputer-release` and `t-embed-release`.
- [ ] AC14 — The 61 pages of section 2 exist, each with an example before its options. The pages marked moved or removed in section 6 are gone from `docs/`.
- [ ] AC15 — Facts. The six known errors are fixed. Section 7 is complete, and the verifier finds each row at its destination. The verifier checks 25 statements, from at least 15 pages, against the source and finds none wrong.
- [ ] AC16 — Tests follow the pages.
  - Updated: `test_nfc_docs`, `test_led_apps`, `test_bala_led_app`, `test_release_online`, `test_release_workflow`, and `test_wiki_is_product_docs`, whose existing ID check now also reads the pages under `apps/` and `sdk/`.
  - `python -m pytest -q` and `make -C tests/host test` pass, and the CI floor follows the count. No new test judges wording, length or the presence of a page.
- [ ] AC17 — No reference to a moved or removed page is left: `git grep` finds none of the old paths or addresses outside `specs/` and `CHANGELOG.md`. The root README links the new addresses. CLAUDE.md, CONTRIBUTING.md and `docs/dev/contributing.md` carry the rule of section 8, and `CHANGELOG.md` has an entry.
- [ ] AC18 — Reader review. The verifier opens the built site at 390 px and answers each question from the single page it lands on, found by search or in at most three clicks. The page and the sentence that answers go in the verification record.
  1. How do I stop an app?
  2. How do I read a register of my sensor?
  3. How do I add an app?
  4. How do I start an app that is on my SD card from the shell?
  5. How do I copy my garage remote?
  6. How do I join my WiFi from the command line?
  7. How do I put my own wallpaper on the launcher?
  8. How do I take the SD card out safely?
  9. Which app plays a WAV file, and where do I put the file?
  10. My board seems frozen. What do I do?

## Out of scope

- The on-device manual: copying pages to `/sd/share/man/` and a `man` command. A separate spec.
- WIKI-02 and WIKI-03 (section 11). Pages that move here are not rewritten beyond format and links.
- Any change to what an app or command does, even when writing its page reveals a defect: report it.
- Kernel, loader, ABI, `libdune`, board and profile files, bspgen-generated files.
- Launcher categories (`_CATEGORIES`, `appmeta_category_t`) and the release catalogue format.
- Redirects, a new theme, mkdocs plugins, tests on prose. The published specs and ADRs, except a broken path in an ADR.

## Risks

- **61 pages written from habit rather than from the code.** The first pass already had six errors. Mitigation: AC15, and usage lines taken from each command's own `USAGE` text.
- **A `category:` added to a command by reflex** changes its `.dap` and costs flash. The `cardputer-release` image is close to its block margin. AC13 catches it.
- **Rules that reach the moved pages.** `test_bala_led_app` forbids naming GPIO25 or the audio device in any `apps/user/bala` file. `test_led_apps` forbids one project name under `sdk/led` and `apps/user/leds`, and compiles a snippet out of the LED page.
- **Conflicts with four branches.** linux-02 and linux-03 rewrite the same user pages and rename commands. Section 10 is the procedure.
- **Size of the site with thousands of apps.** 1000 apps give 54 MB and a 3.1 MB index. That is acceptable now; the build time grows with the number of pages.
- **RAM, flash, ABI:** none expected. AC13 proves it.

## Open questions

- Q1 — Commands need a category that does not cost bytes in their `.dap`. Options: (a) a dbt-only field `doc_category` in `duneos.yaml`; (b) one flat "Commands" list, no new field; (c) a header inside the README, which GitHub shows as a table and `man` would have to strip.
  Default: (a). One declaration per app, 0 B, and it can also correct where an app shows in the wiki without moving it in the launcher.
- Q2 — A library has no manifest. Where are its subject and one line declared? Options: (a) `sdk/<area>/library.yaml`; (b) a comment at the top of its README; (c) a shared list.
  Default: (a). It mirrors `duneos.yaml`, and a shared list is what the owner is getting rid of.
- Q3 — Does this land before or after the LINUX and NET-SVC branches?
  Default: before. It needs no board, so it does not wait for theirs, and their new pages then have a home.
- Q4 — Example programs (`hello_world`, `tcp_client`, `uart_echo`) and the launcher: a page now?
  Default: no. The examples belong to "Writing an app", and the launcher already has its guide.
- Q5 — Should something flag a shipped app that has no page?
  Default: no test. The builder and the verifier follow the rule of section 8, because the owner does not want guard tests on documentation.
- Q6 — When letter groups are no longer enough in one category, add sub-categories?
  Default: not now. They need a decision for each app; add them when a category passes a few hundred apps.

## Orchestrator note (2026-12-23)
- Branch docs/readable-wiki; its first pass has known errors, listed above. Pages are plain words, example first, one subject per page.
- Never run git reset, git restore, git checkout -- <path>, git stash, git commit --amend, rm -f; `git mv` and `git rm` are fine for the pages this spec moves or removes. Never create or remove a worktree, never touch a board, never commit `dependencies.lock` or `.duneos_board`. Temporary builds go under `.harness/tmp/`, never /tmp (it is a small RAM disk).

## Round 2 (orchestrator, 2026-12-23), after reading the built site at phone width
- **The site can be built here:** `/home/naej/repos/DuneOS.harness-wt/_tmp/mkdocs-venv/bin/mkdocs build --strict -d .harness/tmp/site` (the two packages of `docs/requirements.txt`, already installed; never run pip). It passes on f420c334. `google-chrome-stable --headless=new --window-size=500,1700 --screenshot=...` with a `--user-data-dir` under `.harness/tmp/` gives the phone view. The verifier needs both for AC1, AC4, AC7, AC9, AC11, AC12 and AC18.
- **No invented output.** Every example output is a real capture or is removed. Captures of today's commands on the four boards are in `/home/naej/repos/DuneOS.harness-wt/_tmp/br/*.log` (read only; the base must have the same command: prefer `l01*` logs). Remove network names, addresses and serial numbers. An app with a screen needs no sample text: say what the user sees and does. Pages concerned: `free`, `klog`, `sd`, `bqinfo`, `wifi`, `radar`, `waves`, `i2cscope`, `files`, `drview`, `g_shell`, and any other found by comparing with the code.
- **Letter groups start above 60 apps, not 30.** With 38 commands the page is mostly letters with one or two lines under each. AC8 is read with 60 and 61.
- **The home page speaks to someone who has just found the project.** Its first screen today says "relocates", "typed function-pointer ABI", "No MMU". Say in two or three plain sentences what DuneOS is and what you can do with it, then the ways in: use a board, write an app, look for an app. The technical paragraph goes to the Architecture page if it is not already there.
- **Missing from AC4, AC12, AC13:** the provoked errors, the scale test and the byte comparison. They are checks to run and record, plus the unit tests AC3 and AC8 ask for.
- The 8 failures of the full pytest run are the known fresh-worktree ones (`test_dap_section_gc`, `test_posix_inventory`): run `python3 tools/dbt.py buildall` first, then they pass.
- The six developer pages that still document `run` are changed by SHELL-RUN-01, not here.
- The defects found in the commands (`tail` on a pipe, `touch` on an existing file, `ls -l` line endings, `iw` hint, `audio_player` message, `tvbgone` board claim, `waves` limits) are recorded by the orchestrator: do not fix them, do not document them as features.
