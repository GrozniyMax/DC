---
name: c-distributed-lab-pa1
description: Implement IFMO PA1-style distributed systems lab: fork-based process tree, full-mesh unnamed-pipe IPC, STARTED/DONE synchronization, strict clang -std=c99 -Wall -pedantic compilation, Docker-only build/run
source: auto-skill
extracted_at: '2026-09-12T14:30:00.000Z'
---

## When to use

Use when the user asks to implement IFMO (ITMO) Programming Assignment 1 or any similar C-based distributed systems lab with:
- Fork-based process tree (parent + N children)
- Full-mesh (fully connected) topology via unnamed pipes
- Message types STARTED/DONE with multicast synchronization
- Strict compilation: `clang -std=c99 -Wall -pedantic` (no warnings)
- Docker-only build and execution
- Logging to `events.log` and `pipes.log`

## Approach

### 1. Extract requirements from PDF

If `pdftotext` is not on PATH (common on macOS with Homebrew):
```bash
/opt/homebrew/bin/pdftotext -layout /path/to/pa1.pdf /tmp/pa1.txt
```
Read the extracted text with `read_file`.

### 2. File structure

```
pa1/
├── Dockerfile          # project root — build + run in container
├── Makefile            # project root — convenience wrappers
├── .dockerignore       # exclude .DS_Store, *.pdf from build context
├── src/
│   ├── lab/            # implementation
│   │   ├── pa1.c       # driver: fork, pipes, STARTED/DONE sync
│   │   ├── ipc.c       # IPC library implementation
│   │   └── io.h        # internal: io_t struct with pipe descriptors
│   └── starter/        # unmodified starter headers (DO NOT MODIFY)
│       ├── common.h
│       ├── ipc.h
│       └── pa1.h
└── pa1_starter_code/   # original archive (reference, untouched)
```

**Key design decision**: `src/lab/` contains only implementation (`.c` + `io.h`), `src/starter/` holds the unmodified starter headers. Dockerfile copies the entire `src` tree into the image and compiles with `-Istarter`. This keeps the repo organized while the build step assembles everything.

### 3. IPC implementation (`ipc.c`)

Key patterns:
- **`read_full` / `write_full`**: retry on short reads/writes and `EINTR` — pipes can deliver partial data.
- **`send(self, dst, msg)`**: write to `write_fd[id][dst]`.
- **`send_multicast(self, msg)`**: loop `dst` from 0 to N-1, skip self, call `send`.
- **`receive(self, from, msg)`**: read `sizeof(MessageHeader)` then `s_payload_len` bytes from `read_fd[id][from]`.
- **`receive_any(self, msg)`**: round-robin scan from `last_from`, call `receive` for each candidate.

### 4. Process topology (`pa1.c`)

- **Parse args manually** (no `getopt` — causes implicit-declaration warning under `-std=c99`):
  ```c
  for (int i = 1; i < argc; ++i) {
      if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
          x = atoi(argv[i + 1]);
      }
  }
  ```
- **Create full mesh**: `pipe()` for every ordered pair (i,j) where i≠j.
  - `write_fd[i][j] = p[1]` (sender i writes)
  - `read_fd[j][i] = p[0]` (receiver j reads)
- **Fork loop**: parent calls `fork()` N-1 times. Child sets `io.id`, calls `close_unused_pipes()`, then `child_work()`.
- **`close_unused_pipes()`**: close all descriptors where the current process is neither sender nor receiver. Parent additionally closes its own write ends (it never sends).
- **Child work**:
  1. Log `STARTED` via `log_started_fmt`, multicast STARTED message to all.
  2. `receive()` from each child (id 1..N-1).
  3. Log `received all STARTED` via `log_received_all_started_fmt`.
  4. (No useful work in this assignment.)
  5. Log `DONE` via `log_done_fmt`, multicast DONE message to all.
  6. `receive()` from each child (id 1..N-1).
  7. Log `received all DONE` via `log_received_all_done_fmt`.
- **Parent**: after fork loop, close unused pipes, receive STARTED from each child, receive DONE from each child, `waitpid()` all children.

### 5. Logging

- **`events.log`**: opened in append mode per process. Each event logged to both stdout and file.
- **`pipes.log`**: opened in append mode per process. Dumps open read/write fds per process.
- **`reset_log_files()`**: truncate both files at program start (parent only).

### 6. Strict compilation requirements

- **No `getopt`** — use manual `argv` loop.
- **Trailing newline** in every `.c` and `.h` file — `clang -Wall -pedantic` emits `-Wnewline-eof` warning.
- **No implicit function declarations** — all functions must be declared before use.
- **No stderr output** from the program.
- **Exit code 0** on success.

### 7. Docker build

```dockerfile
FROM ubuntu:22.04
RUN apt-get update && apt-get install -y --no-install-recommends clang && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY src /app
RUN clang -std=c99 -Wall -pedantic -Istarter lab/ipc.c lab/pa1.c -o pa1
ENTRYPOINT ["./pa1"]
```

**Note**: Dockerfile copies `src` (not `.`), compiles with `-Istarter` so headers from `src/starter` are found. This means the repo structure differs from the assignment's expected deliverable — for the final `pa1.tar.gz` submission, all `.c` and `.h` files must be placed in a single directory at the root of the archive.

### 8. Verification

Run with multiple values of `-p` (1, 2, 3, 10):
- Exit code must be 0.
- Each child (id 1..X) must produce exactly 4 events in `events.log`.
- Total `events.log` lines = 4 * X.
- `pipes.log` must show full mesh (each process has N-1 read fds and N-1 write fds, except parent which has 0 write fds).
- No warnings from `clang -std=c99 -Wall -pedantic`.

## Common pitfalls

1. **Deadlock**: parent must not hold write ends open — close them before receiving, or children block writing.
2. **Missing pipe close**: leaving write ends of other processes open causes `receive()` to never return EOF.
3. **`getopt` under C99**: causes implicit-declaration warning/error. Use manual argv parsing.
4. **Missing trailing newline**: `-Wnewline-eof` warning from clang.
5. **Child returning from main**: child must `return` (not `exit()`) from `child_work()` to avoid re-entering the fork loop.
6. **Pipe buffer overflow**: if a process writes more than 64KB, the pipe blocks. Use `MAX_PAYLOAD_LEN` correctly.
7. **Message payload length**: must not include the null terminator — use `strlen()` not `strlen()+1`.
8. **Repo vs deliverable mismatch**: the Dockerfile uses `COPY src /app` and `-Istarter`, which is fine for development but the final submission archive must have all `.c` and `.h` files in a single directory.
