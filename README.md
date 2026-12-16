# TaskManager

Task Manager for FreeBSD-X: what the computer is doing, and the programs that run.

- The processor, memory, disk and network over the last five minutes; point at a graph
  to read all four at that moment. Memory is what programs use, not files kept at hand.
- Programs by any column, up or down; the desktop's apps by their names. The filter
  takes a name, a user or a process number.
- **End Process** asks first, then asks the program to close. If it's still there after
  some seconds, it can be forced. Only your own programs can be ended.

Part of **FreeBSD-X**, a GUI platform for FreeBSD. The full workspace is a
multi-repo project assembled with the [`repo`](https://gerrit.googlesource.com/git-repo)
tool:

```sh
repo init -u https://github.com/freebsd-x/manifest.git
repo sync
```

## License

Released under the MIT License — see [LICENSE](LICENSE).
