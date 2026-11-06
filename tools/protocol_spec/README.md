# protocol-spec

Checks and renders the golden vectors of a protocol folder, such as `protocols/stow/`.

```yaml
cddl: stow.cddl
sides:
  client: request
  server: response
values:
  stow_hash: [stow-gen, hash, --yaml, stow.yaml]
```

## Vectors

A vector is an exchange: a script of messages between the two sides on one fresh session.

```yaml
exchanges:
  - name: set_already_set
    meaning: A trust-on-first-use item that is already set is ALREADY_SET
    roles: [Guest]
    steps:
      - client: '[6 /set/, 1, 6 /TestTofu/, "first"]'
      - server: '[10 /ok/, 1]'
      - client: '[6 /set/, 19, 6 /TestTofu/, "second"]'
      - server: '[11 /error/, 19, 8 /already-set/, 6, 0]'

malformed:
  - name: malformed
    meaning: An undecodable request is answered with a null tag
    roles: [Guest]
    steps:
      - client_hex: ff
      - server: '[11 /error/, null, 1 /malformed-msg/]'
```

- Each vector has a `name`, a C identifier unique across both sections, a `meaning`, the session's `roles` and its `steps`.
- A step is keyed by its side and holds one message in CBOR diagnostic notation. `/name/` comments are prose and aren't checked. `_2` pins a float to float32.
- `<side>_hex` gives raw bytes instead. It is allowed only as the first step of a `malformed` vector.
- `$name` is replaced by the output of the folder's `values` command of that name.

### Sections

- In `exchanges`, every step matches its side's rule.
- In `malformed`, the first step breaks its side's rule, and the tool checks that it does. Every other step matches. Only implementations of the second side play `malformed` vectors.

## Playing a vector

Every consumer follows the same rules:

1. Each vector runs on a fresh session with its `roles`.
2. The side under test produces exactly the bytes of its steps, in order.
3. After the last step, the side under test sends nothing more.

## The Stow vectors

`protocols/stow/` is the source of truth for the Stow wire format: `stow.cddl` defines the messages, `constants.yaml` names their integers, and `vectors.yaml` holds exchanges recorded against the fixture schema `stow.yaml`. The server (`just test-suite stow_protocol`), the message codec (`just test-suite stow_msg`) and the Python client (`just python_client test`) play the vectors, and each exchange is a test of its own, named after it, in every suite that plays it. `just check` checks every protocol folder.

- A new wire behaviour is tested by adding an exchange, so the server, the codec and the Python client all check it.
- When a step stops matching, the server's replay prints the bytes it sent in hex. `just protocol_spec diag protocols/stow HEX` writes them as a step to paste over the old one.
- A change to `stow.yaml` can move the Describe chunk boundaries of the `connect` exchange. Re-record each failing step of `connect` the same way.

## Constants

`constants.yaml` names the integers of the folder's CDDL; the values come only from the CDDL.

```yaml
cddl: stow.cddl
constants:
  protocol-version: {c: STOW_PROTOCOL_VERSION}           # one `name = <integer>` line
  tag: {c: STOW_TAG_MAX, bound: max}                     # a bound of a `name = <min>..<max>` line
  msg-: {c_enum: stow_message_code, c_prefix: STOW_MSG_, c_count: STOW_MSG_COUNT}
```

- A key ending in `-` is a group of every `<key><suffix> = <integer>` line. In C it is an enum whose members are `c_prefix` and the suffix in upper case, with `-` as `_`, then `c_count` if given.
- Any other key is one constant, a `#define` in C.
- Every `name = <integer>` line of the CDDL must belong to an entry, so a new constant can't be dropped silently. Range lines are rendered only when named.
- Other keys, such as `python`, pass through to `protocol_spec.constants(folder)` for consumers that check their own copies.

The constants need only the base install. Checking, rendering and exporting vectors need the `vectors` extra.

## Command line

| Command | Does |
| --- | --- |
| `protocol-spec check FOLDER` | Validates every vector and fails when an alternative of a side's rule has no step |
| `protocol-spec c FOLDER --prefix P --output-dir DIR` | Renders `P_vectors.c` and its header `P_vectors.h`: `P_sides`, `P_vector_<name>` for each vector, and `P_exchanges` and `P_malformed` with their counts. The X-macros `P_EXCHANGES(X)` and `P_MALFORMED(X)`, with `P` in upper case, expand `X(name)` for each vector. The header defines `protocol_step` and `protocol_vector` |
| `protocol-spec json FOLDER --output FILE` | Exports the vectors in the shape of `vectors.yaml`, each message as `{"hex": ..., "edn": ...}` |
| `protocol-spec constants FOLDER --output FILE` | Renders the constants `constants.yaml` names as a C header |
| `protocol-spec diag FOLDER HEX` | Writes one message's bytes in vector notation, which encodes back to the same bytes. A byte string the CDDL controls with `.cborseq` is written as `<< >>`, one item a line, and a value equal to one of the folder's `values` as `$name`. Add the `/name/` comments by hand |

Python consumers call `protocol_spec.load(folder)`, which reads and validates the folder without writing a file. A load error names every bad step, such as `set_already_set.steps[1]: does not match response: ...`.
