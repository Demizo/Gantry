============
Architecture
============

How the parts of the Stow fit together. Each section links to the page that covers its part in detail.

The Stow at a Glance
====================

.. mermaid::

   %%{init: {"theme": "neutral"}}%%
   flowchart LR
       Schema["stow.yaml"] -.->|generates items| Stow[("Stow")]
       Writer["Module"] -->|set, get| Stow
       Stow -->|notify| Subscriber["Subscribed module"]
       Stow <-->|persistent items| Settings[("Settings")]
       Stow <-->|checked against<br/>item permissions| Server["Stow server"]
       Server <-->|Stow protocol| Peer["Peer device or PC"]

The build generates the Stow's items from the application's :doc:`schema <schema>`. Modules set and get items by ID and can subscribe to be notified when an item changes, see :doc:`api`. Persistent items are loaded at boot and saved shortly after they change. The :doc:`Stow server <server>` lets clients on another device or a PC use the same items, within the permissions of the roles granted to each client's connection.

From Schema to Firmware
=======================

.. mermaid::

   %%{init: {"theme": "neutral"}}%%
   flowchart LR
       subgraph Configure["CMake configure"]
           Board["Board stow.yaml<br/>(if present)"] -->|3| Gen
           App["App stow.yaml"] -->|2| Gen
           Fragments["Library stow fragments"] -->|1| Gen
           Gen["stow-gen<br/>merge in order (later wins),<br/>validate"] --> Items["Generated C<br/>items, enums, structs"]
           Peer["Peer's stow.yaml"] --> GenClient["stow-gen client"]
           GenClient --> Bindings["Generated C client<br/>for chosen peer items"]
       end
       Items --> Firmware
       Bindings --> Firmware

Generation runs when CMake configures the build, so editing a schema file reconfigures it. A device that reads a peer's Stow also generates C bindings from the peer's schema, for the items it lists, see :doc:`client`. The Python client is not generated: it learns a device's items at runtime from the Describe request.

Serving a Link
==============

.. mermaid::

   %%{init: {"theme": "neutral"}}%%
   flowchart TB
       Link["Link (UART, BLE, ...)"] -->|receive| Transport["Transport<br/>(framing)"]
       Transport --> Connection["Connection<br/>(one per peer)"]
       Connection -->|requests<br/>from the peer| Server["Stow server thread"]
       Connection -->|responses and updates<br/>from the peer| Client["Stow client thread<br/>(uses the peer's Stow)"]
       Server <--> Stow[("This device's Stow")]
       Client <-->|requests, callbacks| App["App modules"]
       Server -.->|send| Transport
       Client -.->|send| Transport
       Transport -.->|send| Link

The app owns the link and opens a connection on a transport for each peer, with the roles granted to that peer, see :doc:`server`. One connection carries both directions: the peer's requests go to this device's server, and the peer's responses and updates go to this device's client of the peer's Stow, see :doc:`client`. The server and the client each run one thread shared by every connection, and each can be left out of the build (``CONFIG_STOW_PROTOCOL``, ``CONFIG_STOW_CLIENT``). When a client connects, it checks the peer's items against its generated bindings and reports each one as available, incompatible or missing.

A Set and an Update
===================

.. mermaid::

   %%{init: {"theme": "neutral", "sequence": {"mirrorActors": false}}}%%
   sequenceDiagram
       participant L as Link thread
       participant S as Stow server thread
       participant M as Module thread
       participant F as Settings flush
       L-)S: Set request from the peer
       Note over S: stow_set validates, stores and<br/>runs the callbacks in this thread
       S-)F: persistent item: save after a delay
       S-)M: module's callback queues the change
       S-)S: server's callback queues an Update for later
       S-)L: OK response
       M-)M: later: handles the change
       S-)L: later: Update to each subscribed connection

A set runs in the caller's thread, and so do the subscriber callbacks, with interrupts locked. A callback therefore only queues the change for its own thread. ``STOW_CALLBACK_DEFINE`` and the server drop the change if their queue is full. A module's own set takes the same path from the module's thread.

One Wire Definition
===================

.. mermaid::

   %%{init: {"theme": "neutral"}}%%
   flowchart LR
       subgraph Protocol["protocols/stow/"]
           CDDL["stow.cddl + constants.yaml<br/>message format"]
           Vectors["vectors.yaml<br/>example exchanges"]
       end
       CDDL -->|checks| Vectors
       CDDL -->|a test checks<br/>Python's constants| Python["Python client"]
       Vectors -->|replayed against<br/>the client| Python
       CDDL -->|generates constants| C["C server, client, codec"]
       Vectors -->|replayed against<br/>server and codec| C

The wire format is defined once, in ``protocols/stow/``. The C constants are generated from it, and a test checks the Python client's constants against it. The golden vectors are replayed against the C server, the C codec and the Python client, so all three agree byte for byte, see :doc:`protocol`.
