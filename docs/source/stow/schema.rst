==============
Defining Items
==============

An application declares its Stow items in a ``stow.yaml`` in its root directory. The schema holds the items, the enums and structs they use, the roles clients can hold and the categories that group items. The build generates the Stow from it, and firmware reaches the item IDs, role bits and struct types through ``gantry/stow/stow.h``. A schema can also be assembled from fragments and board overrides, see :ref:`Fragments & Overrides <fragments-overrides>`.

Schema File
===========

The ``stow.yaml`` file contains the following sections:

- ``enums``: Enum types and their possible values
- ``structs``: Custom struct types and their fields
- ``roles``: Possible external device roles
- ``categories``: Categories for organizing items
- ``items``: The items in the Stow

The ``description`` fields do not impact the firmware, they only serve as comments in the schema file and within the generated source code.

Enums
-----

The ``enums`` section lists custom enumerations and their named values. Enum items reference one of these defined enums.

**Example:**

.. code-block:: yaml

   enums:
      Toggle:
        description: "A toggle to enable or disable"
        values:
          - name: DISABLED
            value: 0
          - name: ENABLED
            value: 1

      SpiChipSelect:
        description: "A SPI chip select index"
        values:
          - name: SPI_CS0
            value: 0
          - name: SPI_CS1
            value: 1

Include ``generated_stow_enums.h`` to use the values in C. For example, ``enum Toggle`` has the value ``Toggle_ENABLED``.

Structs
-------

Structs are composite types with named fields. Fields can be any Stow type, including nested structs. The constraints for each field are defined within the struct definition.

**Example:**

.. code-block:: yaml

  structs:
    - name: SpiBuffer
      description: "A SPI buffer containing a chip select and data"
      fields:
        - name: CS
          type: ENUM
          constraints:
            - enum: SpiChipSelect
        - name: Buffer
          type: BUFFER
          constraints:
            - min_len: 0
            - max_len: 512

In C, this struct is ``SpiBuffer_t``, with the fields ``cs`` and ``buffer``. See :ref:`stow-struct-values` for reading one.

Roles
-----

Items in the Stow have role-based access permissions. The roles section defines possible external client roles. There can be up to **16** roles defined.

**Example:**

.. code-block:: yaml

  roles:
    - User
    - Clinician
    - Developer

Each role is a bit in a role mask. In this example, an external client may have the roles ``STOW_ROLE_CLINICIAN | STOW_ROLE_DEVELOPER``, indicating that the client is both a clinician and a developer.

Categories
----------

Categories are strings used to group related items. Each item may belong to multiple categories. Categories do not serve a functional purpose within the firmware. Instead, external devices reading the Stow will see the categories for each item. This information can be used to organize items (e.g. in a user interface).

.. code-block:: yaml

  categories:
    - System
    - BLE
    - SPI

Items
-----

Items are the individual data entries in the Stow. Each item has:

- ``name``: The name of the data item.
- ``categories``: List of categories that the item belongs to.
- ``type``: The :ref:`data type <stow-data-types>` of the item.
- ``storage``: The :ref:`storage type <stow-storage-types>` of the item: ``EPHEMERAL``, ``PERSISTENT`` or ``TOFU``.
- ``permissions``: ``read`` and ``write`` access controls. Each is a list of roles able to access the item. The ``ANY`` keyword can be used to allow access to all roles. The ``INTERNAL`` keyword can be used to restrict access from all roles; only the firmware can access these items.
- ``default``: The default value of the item.
- ``constraints``: The item's value constraints.
- ``custom_validate`` *(optional)*: Name of a C function that can reject values the constraints accept. See :ref:`stow-custom-validation`.
- ``backend`` *(optional)*: Name of the :ref:`storage backend <stow-storage-backends>` that keeps a ``PERSISTENT`` or ``TOFU`` item's stored value.

Firmware names an item by its ``STOW_ID_<NAME>`` ID (e.g. ``STOW_ID_DEVICE_NAME``).

.. _stow-compatibility:

Compatibility
*************

An item's name is its identity across firmware versions. Changing an item's type or constraints makes clients built against the old schema treat the item as incompatible.

Built-in Items
**************

The first two items in the Stow are built in and are not defined in the ``stow.yaml``. The first is the ``StowHash``, a SHA256 hash string of the merged schema and the Zephyr ``VERSION`` file, which lets clients cache the description. When the application has a ``VERSION`` file, the second is the ``FirmwareVersion``, a string derived from it.

Custom Validation
*****************

``custom_validate`` must be a C identifier naming a function that the application provides.

.. code-block:: yaml

   - name: TargetTemperature
     description: "Target temperature with application-specific validation"
     categories: [System]
     type: FLOAT
     storage: PERSISTENT
     permissions:
       - read: ANY
       - write: [User]
     default: 20.0
     constraints:
       - min: 10.0
       - max: 40.0
     custom_validate: target_temp_validate

Constraints by Type
*******************

**Integer / Float**

Integer and float constraints define a range of valid values.

.. code-block:: yaml

   constraints:
     - min: -100
     - max: 100

**String / Byte Array / Buffer**

String, Byte Array, and Buffer constraints define the minimum and maximum lengths for the buffer.

.. code-block:: yaml

   constraints:
     - min_len: 0
     - max_len: 64

**Enum**

Enum constraints reference one of the defined ``enums``. The referenced enum definition contains a list of possible values.

.. code-block:: yaml

   constraints:
     - enum: MyEnumName

**Struct**

Struct constraints reference one of the defined ``structs``. The referenced struct contains the constraints for each field in its definition.

.. code-block:: yaml

   constraints:
     - struct: MyStructName

Example
*******

.. code-block:: yaml

  items:
    - name: DeviceName
      description: "The name of the device"
      categories: [System]
      type: STRING
      storage: PERSISTENT
      permissions:
        - read: ANY
        - write: [User]
      default: "Gantry"
      constraints:
        - min_len: 3
        - max_len: 25

    - name: SerialNumber
      description: "The device serial number"
      categories: [System]
      type: STRING
      storage: TOFU
      permissions:
        - read: ANY
        - write: [Developer]
      default: "0000000000000000"
      constraints:
        - min_len: 16
        - max_len: 16

    - name: BleConnectionState
      description: "The current BLE connection state"
      categories: [System, BLE]
      type: ENUM
      storage: EPHEMERAL
      permissions:
        - read: ANY
        - write: INTERNAL
      default: DISCONNECTED
      constraints:
        - enum: BleConnectionState

    - name: TestInt
      description: "Test int value"
      categories: [System, Test]
      type: INT
      storage: EPHEMERAL
      permissions:
        - read: [User, Clinician]
        - write: [Clinician]
      default: 0
      constraints:
        - min: -100
        - max: 100
      custom_validate: test_custom_validator

    - name: TestFloat
      description: "Test float value"
      categories: [System, Test]
      type: FLOAT
      storage: EPHEMERAL
      permissions:
        - read: ANY
        - write: ANY
      default: 21.5
      constraints:
        - min: 15.0
        - max: 30.0

    - name: TestBytes
      description: "Test bytes"
      categories: [Test]
      type: BYTE_ARRAY
      storage: EPHEMERAL
      permissions:
        - read: ANY
        - write: ANY
      default:
        [0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01]
      constraints:
        - min_len: 12
        - max_len: 12

    - name: TestBuffer
      description: "Test buffer"
      categories: [Test]
      type: BUFFER
      storage: EPHEMERAL
      permissions:
        - read: ANY
        - write: ANY
      default: []
      constraints:
        - min_len: 0
        - max_len: 20

    - name: SpiTxBuffer
      description: "SPI TX buffer"
      categories: [SPI]
      type: STRUCT
      storage: EPHEMERAL
      permissions:
        - read: ANY
        - write: ANY
      default:
        - field: CS
          value: SPI_CS0
        - field: Buffer
          value: []
      constraints:
        - struct: SpiBuffer

Types
=====

Each item's type determines how its value is stored, validated, and serialized. Within the firmware, a value is a :any:`data_value_t` tagged union.

.. _stow-data-types:

Data Types
----------

.. list-table::
   :header-rows: 1
   :widths: 20 20 30 60

   * - Type
     - ``data_value_t`` field
     - Constraints
     - Description
   * - ``ENUM``
     - ``data.int_value``
     - List of possible values and their names
     - Named integer values
   * - ``INT``
     - ``data.int_value``
     - Minimum & maximum values
     - 32-bit signed integer
   * - ``FLOAT``
     - ``data.float_value``
     - Minimum & maximum values
     - 32-bit float
   * - ``STRING``
     - ``data.string_value``
     - Minimum & maximum length
     - Variable length string (statically allocated)
   * - ``BYTE_ARRAY``
     - ``data.buffer_value``
     - Minimum & maximum length
     - Variable length byte buffer (statically allocated)
   * - ``BUFFER``
     - ``data.buffer_value``
     - Minimum & maximum length
     - Variable length byte buffer (dynamically allocated)
   * - ``STRUCT``
     - ``data.raw_value``
     - A struct type containing fields and constraints
     - Composite type with named fields. Fields can be any type, including nested structs

.. _stow-storage-types:

Storage Types
-------------

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - Storage
     - Behavior
   * - ``EPHEMERAL``
     - Resets to its default on reboot.
   * - ``PERSISTENT``
     - Keeps its value across reboots in non-volatile storage.
   * - ``TOFU`` (trust on first use)
     - Can be written only while it holds its default, and never changes after that.

A ``PERSISTENT`` or ``TOFU`` item keeps its stored value in Zephyr Settings unless it names a ``backend``, a C identifier the application defines as a :ref:`storage backend <stow-storage-backends>`. Clients never see the backend, and an ``EPHEMERAL`` item can't have one.

.. code-block:: yaml

   - name: ProvisioningToken
     description: "Provisioning token kept in secure storage"
     categories: [System]
     type: BYTE_ARRAY
     storage: TOFU
     permissions:
       - read: INTERNAL
       - write: [Developer]
     default: []
     constraints:
       - min_len: 0
       - max_len: 32
     backend: secure

Enumerations
------------

Enumerations are stored as integers. To convert between the integer value and its name, use :any:`enum_get_name_from_value` and :any:`enum_get_value_from_name`.

Byte Buffers
------------

The Byte Array and Buffer types are both variable length lists of bytes. Byte Arrays are statically allocated, while Buffers are dynamically allocated. Use Byte Arrays for small or fixed size values, and the Buffer type when the maximum length is large.

Strings are also statically allocated, so consider the Buffer type for large text payloads.

.. _stow-struct-values:

Struct Values
-------------

Struct values are dynamically allocated. A value's ``data.raw_value`` points at the struct type the schema generates for the item. For the ``SpiTxBuffer`` item above:

.. code-block:: c

  data_value_t value = {0};
  if (STOW_GET(STOW_ID_SPI_TX_BUFFER, &value) == SUCCESS)
  {
      const SpiBuffer_t* spi = value.data.raw_value;
      LOG_INF("CS %d, %u bytes", spi->cs, spi->buffer->len);
      STOW_RELEASE(STOW_ID_SPI_TX_BUFFER, &value);
  }

Releasing a struct value releases the dynamically allocated fields it holds.

.. _fragments-overrides:

Fragments & Overrides
=====================

A Stow definition can be assembled from multiple YAML fragments instead of a single ``stow.yaml``. This lets a module's items live in their own file, be reused across apps, and be overridden per app or per board.

By convention, fragment files are named ``*.stow.yaml``. The fully composed definition is written to ``merged.stow.yaml``.

.. note::

   ``CONFIG_GANTRY_STOW`` requires **CMake >= 3.29** to defer fragment composition such that an app (or other modules) can define additional stow fragments.

Registering a fragment
-----------------------

Call ``gantry_stow_add_fragment(<path>)`` from your app's ``CMakeLists.txt``:

.. code-block:: cmake

   gantry_stow_add_fragment(${CMAKE_CURRENT_SOURCE_DIR}/ble.stow.yaml)

A fragment has the same shape as ``stow.yaml`` (``enums``, ``structs``, ``roles``, ``categories``, ``items``), but need not be complete.

Merge order
-----------

Fragments are composed lowest to highest precedence:

1. Fragments registered via ``gantry_stow_add_fragment()``, in registration order.
2. The app's own ``stow.yaml`` content. This is applied on top of all registered fragments, so it's the natural place to override values for a specific app.
3. An auto-discovered board fragment, ``boards/<board target>.stow.yaml``, with the target's ``/`` replaced by ``_`` as in Zephyr's board ``.conf`` files (``boards/nrf52840dk_nrf52840.stow.yaml``). Always highest precedence, if present.

Overrides
---------

Enums, structs, and items are matched by ``name`` across fragments:

- Duplicate definitions are merged.
- If a later fragment redefines something **differently**, only the fields it specifies are patched onto the earlier definition and unspecified fields are inherited.

This means a fragment can define an item in full, and a later layer can override only what it needs to change:

.. code-block:: yaml

   # ble.stow.yaml
   items:
     - name: DeviceName
       description: "The name of the device"
       categories: [General]
       type: STRING
       storage: PERSISTENT
       permissions:
         - read: ANY
         - write: [Session]
       default: "BleDevice"
       constraints:
         - min_len: 3
         - max_len: 25

.. code-block:: yaml

   # stow.yaml
   items:
     - name: DeviceName
       default: "Gantry"

``roles`` and ``categories`` are merged as an ordered union of unique strings.
