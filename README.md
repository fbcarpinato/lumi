# lumi

A small, modern `ls`-style directory lister written in C.

`lumi` lights up your directories with useful context at a glance.

It focuses on human-readable output by default: icons, colors, file kinds, Git status, symlink targets, directory summaries, sorting, JSON output, and terminal-width-aware truncation.

## Features

- Grouped, aligned table output
- Icons and color in interactive terminals
- Git status column when listing inside a Git worktree
- File kind detection for common source, media, archive, and data files
- Symlink support with `name@ -> target`
- Directory summaries with recursive size and immediate child count
- Long mode with permissions and modified time
- Sort by type, name, size, or modified time
- JSON output for scripts

## Build

```sh
make
```

The binary is written to `./lumi`.

Equivalent manual build:

```sh
cc -O2 -Wall -Wextra -pedantic lumi.c -o lumi -pthread
```

## Usage

```sh
./lumi [options] [directory]
```

Examples:

```sh
./lumi
./lumi -a
./lumi -l
./lumi --sort size --reverse
./lumi --json
```

Options:

```txt
-a, --all      Do not ignore entries starting with .
    --json     Output entries as JSON
-l, --long     Show permissions and modified time
    --sort     Sort by type, name, size, or modified
-r, --reverse  Reverse the sort order
-h, --help     Show help
-v, --version  Show version
```

## Install

```sh
make install
```

By default this installs as `lumi` under `/usr/local/bin`.

Use a custom prefix:

```sh
make install PREFIX="$HOME/.local"
```

Uninstall:

```sh
make uninstall
```

## Test

```sh
make test
```

The smoke tests cover help/version output, JSON parsing, sorting, long mode, file kind detection, and symlink rendering.

Test requirements:

- POSIX shell
- `python3` for JSON validation

## Release

Releases are created automatically by GitHub Actions when a version tag is pushed:

```sh
git tag v0.1.0
git push origin v0.1.0
```

The release workflow builds and tests `lumi`, then uploads platform archives and SHA-256 checksum files to the GitHub Release.

## Notes

Directory sizes are recursive. This gives useful output like `10 MB (12 files)`, but it can be expensive for very large trees. Top-level directory sizing is parallelized with pthreads.

Git status is gathered by invoking `git status --porcelain` when the target directory is inside a Git worktree.

## License

MIT. See `LICENSE`.
