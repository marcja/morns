# RTSan toolchain on arm64 macOS

Researched 2026-12-13 for ticket #4 (HARNESS §6: "RTSan catches the rest at test time").
Host: macOS 27.2.1 (26B131), Apple Silicon, Command Line Tools 27.2.0.0.1792721180.

## Finding

- **Apple clang 21** (the system compiler) compiles `[[clang::nonblocking]]` and
  `-Wfunction-effects` diagnoses blocking calls, but **rejects `-fsanitize=realtime`**.
- **Homebrew LLVM supports `-fsanitize=realtime` on arm64 macOS.** Verified with
  `llvm@20` (20.1.8, the oldest formula tested) and `llvm` (23.1.7, current).
  RealtimeSanitizer first shipped in upstream LLVM 20; `llvm@19` was not tested.
- So: normal builds keep Apple clang; an RTSan test configuration needs Homebrew
  `llvm` (or `llvm@20`+) as the compiler. That configuration is not wired up yet.

## Probe

`rt.cpp`, compiled with `-std=c++20`:

```cpp
#include <cstdlib>
void process(float* b, int n) [[clang::nonblocking]] { for (int i=0;i<n;i++) b[i]*=0.5f; }
void bad() [[clang::nonblocking]] { void* p = malloc(4); free(p); }
int main() { float b[4]={1,2,3,4}; process(b,4); void* p=nullptr;
             [&]() [[clang::nonblocking]] { p = malloc(16); }(); free(p); return 0; }
```

## Apple clang

```
$ clang --version
Apple clang version 21.0.0 (clang-2100.4.1.1)
Target: arm64-apple-darwin27.2.0
Thread model: posix
InstalledDir: /Library/Developer/CommandLineTools/usr/bin

$ clang++ -std=c++20 -Wfunction-effects -c rt.cpp -o /dev/null
rt.cpp:3:47: warning: function with 'nonblocking' attribute must not call non-'nonblocking' function 'malloc' [-Wfunction-effects]
rt.cpp:3:58: warning: function with 'nonblocking' attribute must not call non-'nonblocking' function 'free' [-Wfunction-effects]
(+ the same two for the lambda)

$ clang++ -std=c++20 -fsanitize=realtime rt.cpp -o rt
clang++: error: unsupported option '-fsanitize=realtime' for target 'arm64-apple-darwin27.2.0'
```

## Homebrew LLVM

```
$ /opt/homebrew/opt/llvm/bin/clang --version
Homebrew clang version 23.1.7
Target: arm64-apple-darwin27.2.0
Thread model: posix
InstalledDir: /opt/homebrew/Cellar/llvm/23.1.7_1/bin

$ /opt/homebrew/opt/llvm@20/bin/clang --version
Homebrew clang version 20.1.8
Target: arm64-apple-darwin27.2.0
Thread model: posix
InstalledDir: /opt/homebrew/Cellar/llvm@20/20.1.8/bin
Configuration file: /opt/homebrew/etc/clang/arm64-apple-darwin27.cfg

$ /opt/homebrew/opt/llvm/bin/clang++ -std=c++20 -fsanitize=realtime rt.cpp -o rt && ./rt
==68565==ERROR: RealtimeSanitizer: unsafe-library-call
Intercepted call to real-time unsafe function `malloc` in real-time context!
    #0 0x00010469f520 in malloc+0x20 (libclang_rt.rtsan_osx_dynamic.dylib:arm64+0x3520)
    #1 0x000104424724 in main::$_0::operator()() const+0x28 (rt:arm64+0x100000724)
    #2 0x0001044246c0 in main+0x4c (rt:arm64+0x1000006c0)
SUMMARY: RealtimeSanitizer: unsafe-library-call (rt:arm64+0x100000724) in main::$_0::operator()() const+0x28
exit status 134
```

`llvm@20` gives the same report. Notes:

- The runtime is `lib/clang/<ver>/lib/darwin/libclang_rt.rtsan_osx_dynamic.dylib`, linked
  dynamically; a test binary built this way must run on the build machine (or ship the dylib).
- RTSan aborts (exit 134) on the first violation by default; `RTSAN_OPTIONS=halt_on_error=false`
  reports and continues (exit 0), which suits a "list all violations" test run.
- `-Wfunction-effects` and `-fsanitize=realtime` combine: the same Homebrew compile also
  printed the four static warnings.
- Homebrew bottles exist for `llvm@19` through `llvm@22` and `llvm` on arm64 (checked
  with `brew info`); only `llvm@20` and `llvm` were installed and run.
