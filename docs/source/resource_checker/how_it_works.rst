============
How It Works
============

The resource checker asks one question about every resource a function holds: is anything still owed when the function returns? The tags and rules themselves are in :doc:`index`.

Why a Checker
=============

A leaked reference does nothing visible when it happens. The block stays allocated, the pool fills slowly, and an allocation fails hours later in unrelated code. A reference released twice frees a block that someone else still holds. Both bugs are easy to see in the function that causes them and hard to trace from anywhere else, so the checker reports them at build time, in that function.

From Source to Findings
=======================

.. mermaid::

   %%{init: {"theme": "neutral"}}%%
   flowchart TD
       Source["C source<br/>with @acquires, @releases tags"] --> Graph["Control flow graph<br/>per function"]
       Graph --> Track["Track each resource<br/>along every path"]
       Track --> Findings["Findings"]

The checker reads C as written, so it needs no build, include paths or compile flags. Each function becomes a control flow graph.

One Fact per Resource
=====================

The checker identifies a resource by the identifier that holds it and its class, such as ``(buffer, memory)``. A class is just a name, so events, Stow values, locks and ``net_buf`` are checked the same way as memory. At every point in a function, that pair has a single yes or no fact: is it owed?

.. mermaid::

   %%{init: {"theme": "neutral"}}%%
   stateDiagram-v2
       direction LR
       [*] --> Settled
       Settled --> Owed: acquire
       Owed --> Settled: release
       Settled --> [*]: return
       Owed --> Leak: return

       classDef leak stroke:#c0392b,stroke-width:3px
       class Leak leak

An acquire makes the resource owed, and a release or a hand-off such as :any:`PASS_OWNERSHIP` settles it. On the branch where a check shows the acquire failed, nothing is owed. Any other code leaves the fact alone.

Every Path
==========

This function leaks on one of its three paths:

.. code-block:: c

    int send_reading(int reading)
    {
        void* buffer = MEM_ALLOC(16);
        if (buffer == NULL)
        {
            return -ENOMEM;
        }
        if (reading < 0)
        {
            return -EINVAL;
        }
        publish(buffer, reading);
        MEM_UNREF(buffer);
        return SUCCESS;
    }

.. mermaid::

   %%{init: {"theme": "neutral"}}%%
   flowchart TD
       Alloc["buffer = MEM_ALLOC(16)<br/>owed if non-NULL"] --> Null{"buffer == NULL"}
       Null -->|"yes: not acquired"| NoMem(["return -ENOMEM<br/>settled"])
       Null -->|no| Check{"reading < 0"}
       Check -->|yes| Invalid(["return -EINVAL<br/>owed: leak"])
       Check -->|no| Release["publish(buffer, reading)<br/>MEM_UNREF(buffer)"]
       Release --> Done(["return SUCCESS<br/>settled"])

       classDef leak stroke:#c0392b,stroke-width:3px
       class Invalid leak

.. code-block:: text

    ERROR: Variable 'buffer' allocated/referenced on line 3 was not released. Leaked at line 10

``MEM_ALLOC`` is tagged ``on-non-null``, so ``return -ENOMEM`` is clean. The ``-EINVAL`` return still owes the buffer. Moving the check above the allocation fixes it.

Where paths join, a resource counts as settled only if it is settled on every path into the join. A resource owed on any path into a return is a leak, whether or not that path ever runs. Loops are followed until the facts stop changing.

Each Function Stands Alone
==========================

The checker never follows a call into another function. Tags are the contract at the boundary:

.. code-block:: c

    /** @acquires memory return on-non-null */
    void* custom_alloc(void);

The body of ``custom_alloc`` must return the block, and each caller must release it. Both sides are checked against the same tag.

Why Simple Is Enough
====================

One yes or no per name would be far too weak for arbitrary C. It is enough for Gantry because the memory model was designed so that ownership lines up with names. Four conventions do that:

.. list-table::
   :header-rows: 1

   * - Convention
     - What it gives the checker
   * - The function that acquires a resource releases it, or hands it off explicitly.
     - Each function can be checked on its own.
   * - Resources live in named locals.
     - Every resource has a name to track.
   * - One identifier holds one reference.
     - Yes or no is enough. Nothing has to be counted.
   * - Resource calls go through named functions or tagged function pointers.
     - Every acquire and release can be looked up.

The cost is a little ceremony at call sites: moving a field into a local, a tag on a function pointer, a marker at a hand-off.

The same analysis, asked whether a name is already released or still held, also finds a second release, a use after release, and an acquire over a live reference.

Limitations
===========

The checker can miss bugs, but it keeps false alarms rare for code that follows the conventions, and reports code it can't reason about rather than skipping it.

**It sees names, not values.** A copy is a new name, so ``alias = block; MEM_UNREF(alias)`` is reported as a leak of ``block``. Release through the name that acquired it. A struct field has no name to track, so releasing one is rejected outright.

**It trusts its boundaries.** A tag or a :any:`PASS_OWNERSHIP` marker is taken at its word. A wrong tag or a misplaced marker hides a leak, which is why a marker flags the hand-off for review. Functions assigned to a tagged function pointer are not checked against its tag.

**It doesn't correlate branches.** A second release is reported only when every path to it has already released. A release on one branch followed by another after the branches join is missed. Reporting it would raise false alarms on code where the two branches can't both run.

**It sees one function on one thread.** Two threads racing to drop the last reference to a block are outside its model.
