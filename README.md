# sadaf (صدف) — a Unix mini-shell

`sadaf` (Arabic for *"seashell"*) is a small, POSIX-based Unix shell built in C++ as a hands-on study of process management, pipes, redirections, and signals.

> Because a shell should have a shell's name.

---

## Origin & Honest Context

This project started as an **Operating Systems lab assignment** at Alexandria University, built on top of a course-provided starter template (`SimpleCommand` / `Command` skeleton). Rather than generating a full shell from scratch, the goal was to implement the execution engine manually, understand every system call underneath it, and debug real C/POSIX memory and signal bugs by hand.

While debugging it, the architecture—and the mistakes caught along the way—made me enjoy low-level Unix programming enough that I plan to keep evolving `sadaf` beyond the lab into a personal sandbox for learning how shells and **Bash** actually work under the hood.

### Why Are the Original Comments Still Here?

This initial release keeps the code in the exact snapshot discussed and approved during our **TA code walkthrough** (where it earned a strong lab mark). The inline notes, commented-out experiments, and verbose debugging comments were intentionally left in place to reflect how the project was actually learned and defended. Upcoming refactors and fixes will happen in clean commits on top of this baseline.

---

## Features

- **Tokenization & Parsing:** Breaks input into commands, arguments, pipes, redirections, and background markers.
- **Arbitrary-Length Pipelines (`|`):** Relays `prev_pipe_read` across chained `fork()` + `execvp()` calls while closing unused pipe ends to prevent deadlocks and FD leaks.
- **I/O Redirection:** Supports `<`, `>`, `>>`, `2>`, and `>>&` using `open()` and `dup2()` (input applied to the first command in a pipeline; output/error applied to the last).
- **Wildcard Expansion:** Expands `*` and `?` patterns via `glob()` with `GLOB_NOCHECK`.
- **Built-in Commands:** `cd` (with `HOME` fallback) and `exit`, plus graceful `Ctrl-D` (EOF) handling.
- **Background Execution (`&`):** Runs commands asynchronously without blocking the prompt via `waitpid()`, while foreground loops retry on `EINTR`.
- **Signal Handling & Logging:** Ignores `SIGINT` in the shell parent and reaps terminated child processes in a `SIGCHLD` handler that saves/restores `errno` and logs events to `myShell_log.txt` using `write()` with manual timestamp/PID formatting (avoiding `printf` and `malloc`).

---

## Project Structure

| File | Purpose |
| :--- | :--- |
| `command.cc` | Parsing, pipeline/redirection execution, built-ins, `SIGINT`/`SIGCHLD` handlers, and main loop |
| `command.h` | `SimpleCommand` and `Command` struct declarations |
| `tokenizer.cc` / `tokenizer.h` | Whitespace-based lexer and `TokenType` definitions |
| `Makefile` | Build configuration (`g++ -Wall -g -std=c++11`) producing `./myshell` |

---

## Build & Run

Requires a Linux/Unix environment with `g++` and `make`.

```bash
git clone https://github.com/kengit1/sadaf-shell
cd sadaf-shell

make
./myshell
```

To clean build artifacts:

```bash
make clean
```

### Example Commands

```bash
myshell> ls -la | grep .cc
myshell> cat < input.txt | wc -l > count.txt
myshell> ls *.h
myshell> sleep 5 &
myshell> cd ~
myshell> exit
```

*(Note: `myShell_log.txt` is generated automatically in the working directory to track reaped child PIDs.)*

---

## Bugs Found & Fixed During Development

Working through real crashes instead of guessing taught the most valuable lessons of this project:

1. **Operator Precedence Bug in `SIGCHLD` Handler**
   - *Before:* `while ((pid = waitpid(-1, &status, WNOHANG) > 0))` — because `>` binds tighter than `=`, `pid` received the boolean result (`0` or `1`) instead of the actual PID, logging `"Child Process 1 terminated."` every time.
   - *Fix:* `while ((pid = waitpid(-1, &status, WNOHANG)) > 0)`

2. **Double-Free on Empty Input in `parse()`**
   - *Symptom:* `free(): double free detected in tcache 2` when hitting Enter on a blank line.
   - *Cause:* `currentSimpleCommand` was deleted in the `TOKEN_EOF` branch and deleted again in the post-loop `else` block.
   - *Fix:* Set `currentSimpleCommand = nullptr` after the first `delete` and guard the second `delete` with a null check.

3. **Segfault in `built_ins()` on Empty Command**
   - *Cause:* Dereferencing `_simpleCommands[0]->_arguments[0]` without bounds checks; tracked down via a **GDB** backtrace inside `std::string`'s constructor.
   - *Fix:* Added early guards checking `_numberOfSimpleCommands == 0` and `_simpleCommands[0]->_numberOfArguments == 0`.

4. **Input Redirection Applied to the Wrong Pipeline Stage**
   - *Symptom:* `cat < in.txt | grep x` left `cat` waiting on terminal input while `grep` read nothing useful from the pipe.
   - *Fix:* Applied `_inputFile` redirection on `i == 0` (the first command), keeping output/error redirection on the last command (`i == _numberOfSimpleCommands - 1`).

5. **Uninitialized Command Flags (Starter Template Bug)**
   - *Fix:* Initialized and reset `_append` and `_out_error` in `Command::Command()` and `Command::clear()` so flags from one command would not leak into the next.

---

## Known Issues (Post-Lab Code Review)

After reviewing the submitted snapshot more closely, a few subtle bugs were spotted and queued for the next pass:

- **Heap allocation size bug in `Command::Command()`:** Allocates `malloc(_numberOfSimpleCommands * sizeof(SimpleCommand *))` when `_numberOfSimpleCommands` is `0` instead of `_numberOfAvailableSimpleCommands` (`1`). Likely masked by glibc's minimum chunk size, and should be caught cleanly with `-fsanitize=address`.
- **`SIGINT` inheritance into children:** Setting `signal(SIGINT, SIG_IGN)` in the shell is inherited across `fork()`/`execvp()`, meaning foreground children ignore `Ctrl-C` unless `signal(SIGINT, SIG_DFL)` is restored in the child branch before `execvp()`.
- **Strict async-signal-safety of `localtime_r()`:** While `printf`/`malloc` were avoided, `localtime_r()` is thread-safe rather than strictly async-signal-safe under POSIX; logging raw epoch timestamps or deferring formatting via a `sig_atomic_t` flag is cleaner.
- **Minor `>>&`, bounds, and cleanup issues:** `_append = 1` is commented out for `>>&` (currently truncates instead of appending), `_errFile` is opened before `dup2(1, 2)` when `_out_error` is set, `tokens[i + 1]` in `parse()` needs a bounds check on malformed trailing redirections, `Command::clear()` doesn't `free(_simpleCommands)` (no destructor), and `fork() == -1` leaves `-1` in `pids[i]` before `waitpid()`.
- **Tokenizer scope:** Splits on whitespace only — no quote handling (`"..."` / `'...'`), escaping, or unspaced operators (e.g., `ls|grep`).

---

## Roadmap — Growing Into a Bash Learning Lab

The long-term idea is to fix the review items above, compile with AddressSanitizer (`-fsanitize=address,undefined`), and gradually implement features that mirror how Bash works:

- [ ] Fix the known bugs listed above and add a proper `~Command()` destructor (or move to `std::vector` / RAII)
- [ ] Add quoting (`"..."`, `'...'`), escaping, and unspaced operator tokenization
- [ ] Support environment variable expansion (`$VAR`, `$?`) and `export`
- [ ] Add command history and basic line editing
- [ ] Explore job control (`jobs`, `fg`, `bg`, process groups with `setpgid`) and logical chaining (`&&`, `||`)
