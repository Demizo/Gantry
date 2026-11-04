# Resource Checker

Reports a resource that is acquired in a function and not released exactly once on every path to a `return`, or that is used after its release. It reads C syntax via [tree-sitter](https://tree-sitter.github.io/tree-sitter/). What counts as an acquire or a release is declared in doc comment tags:

```c
/** @acquires memory return on-non-null */
void* mem_alloc(size_t size);

/** @releases memory block */
void mem_unref(void* block);
```

Annotations for common Zephyr APIs are bundled.

## Install

```sh
uv add --dev "resource-check @ git+https://github.com/Demizo/Gantry#subdirectory=tools/resource_check"
```

## Use

```sh
uv run resource-check <path>... [--annotations <file-or-dir>]...
```

The tag syntax and the checker's limits are described in the
[Gantry documentation](https://github.com/Demizo/Gantry/blob/main/docs/source/resource_checker/index.rst).
