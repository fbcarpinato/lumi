# Contributing

Contributions are welcome.

## Development

Build:

```sh
make
```

Run tests:

```sh
make test
```

Clean generated files:

```sh
make clean
```

## Guidelines

- Keep the CLI fast for common listings.
- Prefer small, focused changes.
- Keep JSON output stable and valid.
- Add smoke-test coverage for new flags or output modes.
- Avoid adding dependencies unless they materially improve the project.

## Code Style

The project is currently a single C source file. Use `clang-format` when available:

```sh
make format
```

If formatting changes are noisy, keep edits minimal and readable.
