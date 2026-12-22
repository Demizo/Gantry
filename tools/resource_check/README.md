# Resource Checker

Reports a resource that is acquired in a function and not released exactly once on every path to a `return`, or that is used after its release. It reads C syntax via [tree-sitter](https://tree-sitter.github.io/tree-sitter/). What counts as an acquire or a release is declared in doc comment tags:

```c
/** @acquires memory return on-non-null */
void* mem_alloc(size_t size);

/** @releases memory block */
void mem_unref(void* block);

/** @acquires message out on-success */
int message_receive(struct message** out);
```

A tag names a class of resource, then a parameter or `return`. A release matches an acquire of the same class. `on-non-null` means the call acquires only when it returns non-NULL, and `on-success` only when it returns 0. Test such a result directly in an `if`, before any other use of it.

A function called from other files carries its tag on its header declaration.

When a function stops owning a resource in a way no tag describes, such as by storing it in a struct field or freeing it without a tagged call, mark that point with an empty macro that releases any class:

```c
/** @releases * x */
#define PASS_OWNERSHIP(x)

queue->head = block;
PASS_OWNERSHIP(block);
```

The name is your choice; this one is Gantry's. Keep the body empty, or a marker on a path that may have already released the resource is not reported.

Annotations for common Zephyr APIs are bundled, with the classes `irq`, `spinlock`, `mutex`, `net_buf`, `heap` (`k_malloc`) and `mem_slab`. A tag of your own that acquires or releases one of these resources uses the same class.

## Install

```sh
uv add --dev "resource-check @ git+https://github.com/Demizo/Gantry#subdirectory=tools/resource_check"
```

## Use

```sh
uv run resource-check <path>... [--annotations <file-or-dir>]...
```

Check the whole source tree in one run, or name the headers outside the checked paths with `--annotations`. A function whose tag the run doesn't read is unknown to it, which causes both false leaks and missed ones.

Each finding prints as `path:line: error: message`. A leak is reported at the return that leaves the resource held:

```text
src/sensor.c:10: error: memory 'buffer' acquired on line 3 was not released
```

The tag syntax and the checker's limits are described in the
[Gantry documentation](https://github.com/Demizo/Gantry/blob/main/docs/source/resource_checker/index.rst).
