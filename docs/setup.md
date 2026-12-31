# Development Environment Setup (macOS, Apple Silicon)

Work through this once, top to bottom. Each step ends with a **check**: don't move on until it passes. Expect it to take about 45 minutes.

> Writing a setup guide like this is itself a job habit. Teams call it an onboarding doc. When something here is wrong or missing, fix this file in a PR.

---

## 1. Apple command-line tools

You already have Xcode, which provides Apple clang, `make`, `git`, and the macOS SDK. Accept the license and confirm the tools are selected:

```bash
sudo xcodebuild -license accept
xcode-select -p
```
**Check:** prints `/Applications/Xcode.app/Contents/Developer`, and `clang++ --version` shows Apple clang.

## 2. Build tools (Homebrew)

```bash
brew install cmake ninja llvm gh jq
```

| Package | Why |
|---|---|
| `cmake` | Build system (needs ≥ 3.25) |
| `ninja` | Fast build backend used by the presets |
| `llvm` | `clang-format`, `clang-tidy`, and a clang with **libFuzzer**, which Apple clang doesn't include |
| `gh` | GitHub CLI for repos, issues, and PRs |
| `jq` | Reading the journal file (`jq . data/journal.jsonl`) |

Make LLVM's tools reachable **without** replacing Apple clang as your default compiler. Add this line to `~/.zshrc`:

```bash
export PATH="$PATH:$(brew --prefix llvm)/bin"
```
It's added at the *end* of PATH on purpose: `/usr/bin/clang++` (Apple) still wins, but `clang-format` and `clang-tidy` are only found in LLVM's folder, so those come from there. Then run `source ~/.zshrc`.

**Check:**
```bash
cmake --version        # 3.25 or newer
ninja --version
clang-format --version # Homebrew LLVM
clang-tidy --version
which clang++          # /usr/bin/clang++  (Apple; this is what you want)
```

## 3. Git and GitHub

```bash
git config --global user.name "Your Name"
git config --global user.email "you@example.com"
git config --global init.defaultBranch main
git config --global pull.rebase true

ssh-keygen -t ed25519 -C "you@example.com"   # press Enter for the default path; set a passphrase
gh auth login                                 # choose GitHub.com, SSH, upload the key you just made
```
**Check:** `ssh -T git@github.com` says "Hi <username>!".

## 4. Editor

**VS Code** (free) with these extensions:
- **clangd** (by LLVM): autocomplete, go-to-definition, and inline errors. If prompted, **disable** Microsoft's C/C++ IntelliSense, since the two conflict.
- **CodeLLDB**: debugger
- **CMake Tools**: optional; it understands `CMakePresets.json`

The repo's `.clangd` file points clangd at `build/dev/compile_commands.json`, so it works after the first configure in step 5. Turn on **Format on Save**: clangd uses the repo's `.clang-format`.

**CLion** is a good alternative (free for non-commercial use) and reads the presets directly.

**Check:** after step 5, open `src/mllp.cpp` and hover over `FeedResult`. A tooltip should appear with no red squiggles.

## 5. Build and test the skeleton

```bash
cd ~/Desktop/hl7-engine
cmake --preset dev          # configure; downloads GoogleTest + nlohmann/json the first time
cmake --build --preset dev
ctest --preset dev
```
**Check:** `100% tests passed out of 3`, and 6 tests listed as **Disabled**. The disabled ones are the `FrameDecoder` tests you'll turn on in task 2.

Also try:
```bash
./build/dev/hl7-engine        # "not implemented yet": expected for now
cmake --preset tidy && cmake --build --preset tidy   # clang-tidy: should print no errors
```

## 6. Put it under version control (your first commit)

```bash
cd ~/Desktop/hl7-engine
git init
git add .
git status                   # read this: is anything there that shouldn't be? (build/ must not appear)
git commit -m "Initial skeleton: CMake, CI, design doc for M0"
gh repo create hl7-engine --private --source . --push
```
**Check:** open the repo on GitHub and go to the **Actions** tab. CI should run on Linux and macOS and pass.

Then set up how you'll work:
- Settings → Branches → add a rule for `main`: require a pull request and require the `ci` checks to pass.
- Create one Issue for each task in [design/M0.md §10](design/M0.md#10-task-breakdown) (tasks 2–8).

## 7. Daily workflow

```bash
git switch main && git pull
git switch -c task-2-frame-decoder          # one branch per issue
# ... remove DISABLED_ from one test, run it, watch it fail, implement, watch it pass ...
cmake --build --preset dev && ctest --preset dev
git add -p                                  # review every hunk before staging it
git commit -m "FrameDecoder: emit frames on FS CR"
git push -u origin HEAD
gh pr create --fill                         # write: what changed, how you tested it
```
Merge only when CI is green. Squash-merge keeps `main` readable.

## 8. Fuzzing

```bash
cmake --preset fuzz && cmake --build --preset fuzz
mkdir -p build/fuzz/corpus build/fuzz/corpus_message
./build/fuzz/fuzz_frame_decoder build/fuzz/corpus -max_total_time=60
./build/fuzz/fuzz_message build/fuzz/corpus_message fuzz/messages -max_total_time=60
```
The second one starts from the synthetic messages in `fuzz/messages`.

**Check:** each runs for 60 s and prints `Done`. If one finds a crash, it writes a `crash-*` file you can replay with `./build/fuzz/fuzz_frame_decoder crash-<id>`.

If the fuzz build fails with linker errors about `libc++`, run `brew info llvm` and compare its "To use the bundled libc++" instructions with the `CMAKE_EXE_LINKER_FLAGS` in `CMakePresets.json`.

## 9. Useful daily tools (already on macOS)

| Task | Command |
|---|---|
| Send a test message | `scripts/send.sh localhost 2575` |
| See raw bytes on the wire | `scripts/send.sh \| xxd` or `nc -l 2575 \| xxd` |
| Check what's listening on a port | `lsof -nP -iTCP:2575 -sTCP:LISTEN` |
| Read the journal | `jq . data/journal.jsonl` |
| Debug a crash | `lldb ./build/dev/hl7-engine`, then `run`, then `bt` |

## Troubleshooting

| Symptom | Fix |
|---|---|
| `CMake 3.25 or higher is required` | `brew upgrade cmake` |
| `ninja: not found` during configure | `brew install ninja` |
| CI **format check** fails but it looks fine locally | Different clang-format versions format slightly differently. Run `clang-format -i` on the files CI lists. If it keeps happening, pin the same major version locally and in CI. |
| ASan says `detect_leaks is not supported` | Expected: LeakSanitizer isn't available on macOS/arm64. Linux CI still checks leaks. |
| clangd shows errors in every file | Run `cmake --preset dev` first so `build/dev/compile_commands.json` exists, then restart clangd from the VS Code command palette. |
| Configure hangs or fails downloading | FetchContent needs internet the first time. After that, deps are cached in `build/dev/_deps`. |
