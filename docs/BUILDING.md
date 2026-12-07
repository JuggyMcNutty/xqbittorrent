# Building

The build runs on Linux (Debian, Arch, or WSL on Windows). It needs `git`, `cmake` (3.25 or later), `ninja`,
`python3` and a host C/C++ compiler. The toolchain build needs xsdk's prerequisites as well; see
`third_party/xsdk/docs/GETTING_STARTED.md`.

## 1. Clone with submodules

```sh
git clone --recursive https://github.com/JuggyMcNutty/xqbittorrent
# or, in an existing clone:
git submodule update --init --recursive
```

## 2. Toolchain and xsdk

```sh
scripts/bootstrap.sh
```

This builds GCC 15, binutils and newlib for `powerpc-xsdk-elf` into `~/xsdk-gcc`, using xsdk's
`third_party/xsdk/tools/toolchain/build.sh`. Set `XSDK_TOOLCHAIN=<prefix>` to install somewhere else. Then it runs `make` in
`third_party/xsdk` to build `libxsdk.a`. The toolchain step is skipped when the toolchain is already there.

## 3. Console build

```sh
scripts/build-xex.sh            # -> build-xsdk/xqbittorrent.xex
```

This also builds `xqb-hello.xex`, `xqb-console-test.xex` (engine checks), `xqb-bench.xex` (timings) and
`xqb-soak.xex` (load test); see
[CONSOLE_TESTING.md](CONSOLE_TESTING.md). `scripts/package.sh` makes the release zip: the `.xex`, `webui/`
(VueTorrent, its names over 42 bytes fitted to FATX) and `cacert.pem`, which must sit together. Copy that folder to
the console, for example over FTP to `hdd:\Apps\xqbittorrent\`, and launch it from the dashboard. The log is
written beside it as `xqbittorrent.log`.

## 4. Host build and tests

```sh
scripts/build-host.sh           # configures build-host/, builds, runs ctest
```

The host build has the same app headless (`build-host/xqbittorrent`, like qbittorrent-nox; data in
`$XQBITTORRENT_HOME`) and the tools the tests use:

| | |
|---|---|
| `xqb_unit_tests`, `xqb_unit_tests_xsdk_reactor`, `xqb_unit_tests_fd` | unit tests; the second runs Asio and libtorrent on the console's reactor (poll-backed select in chunks of 8, loopback interrupter), the third libtorrent's storage on the console's open-file cache |
| `xqb-peer` | the Session as a command-line peer (create / get / seed) |
| `xqb-ui-shots` | the console UI rendered in software and driven by a simulated gamepad, to PNGs |
| `xqb-soak` | many torrents over loopback, memory watched, restarted from `BT_backup` |

The interop tests need a stock `qbittorrent-nox` (CI downloads the static build of qBittorrent 5.3.1):

```sh
tests/interop/run.py --qbt qbittorrent-nox --xqb build-host/xqb-peer
tests/interop/api_check.py --qbt qbittorrent-nox --xqb build-host/xqbittorrent
tests/interop/crash_check.py --qbt qbittorrent-nox --xqb build-host/xqbittorrent
tests/interop/gui_check.py --xqb build-host/xqbittorrent        # needs Playwright and Chromium
```

## Dependencies

Submodules: xsdk, [imgui-xenon](https://github.com/xenosworks/imgui-xenon), wolfSSL 5.9.4, qrcodegen, pugixml, and
two ports made for this project:

- [boost-xenon](https://github.com/JuggyMcNutty/boost-xenon): Boost 1.90's headers with Boost.Asio on xsdk
  (poll-backed select reactor, loopback-socket interrupter, no signals or pipes)
- [libtorrent-xenon](https://github.com/JuggyMcNutty/libtorrent-xenon): libtorrent 2.0.16 on xsdk (64-bit files through
  the kernel, an open-file cache, getentropy, no mmap, a default route on eth0, listening on 0.0.0.0 only, TLS through
  wolfSSL's OpenSSL layer)

Both forks are submodules on their `xenon` branches. A change to one is committed and pushed there first, then the
submodule pointer here (`git add third_party/<fork>`).

xsdk comes from our fork, [JuggyMcNutty/xsdk](https://github.com/JuggyMcNutty/xsdk), whose `main` is upstream's
([xenosworks/xsdk](https://github.com/xenosworks/xsdk)) plus fixes found here and sent upstream as pull requests. Keep it
merged with upstream; in `third_party/xsdk` the fork is `origin` and xenosworks `upstream`:

```sh
git -C third_party/xsdk fetch upstream
git -C third_party/xsdk merge upstream/main      # then push to origin main, rebuild, test, git add third_party/xsdk
```

A fix goes on a branch from `upstream/main`, is pushed to the fork and proposed upstream (`gh pr create --repo
xenosworks/xsdk`), and is merged into the fork's `main` for our use until upstream has it. Open:
[xenosworks/xsdk#10](https://github.com/xenosworks/xsdk/pull/10), thread_local destructors run before their storage is
freed.

A clone from before the switch needs `git submodule sync third_party/xsdk` once.

`src/compat` fills the POSIX gaps they need on xsdk (`sys/ioctl.h`, `sys/uio.h`, `sendmsg`/`recvmsg`, `getnameinfo`,
`inet_pton`/`inet_ntop` for IPv6 text, IPv6 types, ...). Its headers shadow xsdk's (`#include_next`): after adding a
new one, reconfigure and rebuild from clean (`cmake --build build-xsdk --target clean`), or objects built before keep
xsdk's.
