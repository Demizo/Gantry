import re

import pytest
import yaml

from stow_gen.validator import validate

SCHEMA = """
enums:
  Mode:
    description: "Mode"
    values:
      - name: "OFF"
        value: 0
structs:
  - name: Pair
    description: "Pair"
    fields:
      - name: Count
        type: INT
        constraints:
          - min: 0
          - max: 1
roles:
  - Guest
categories:
  - General
items:
  - name: Level
    description: "Level"
    categories: [General]
    type: INT
    storage: EPHEMERAL
    permissions:
      - read: ANY
      - write: ANY
    default: 0
    constraints:
      - min: 0
      - max: 1
"""


def test_quoted_names_are_accepted():
    validate(yaml.safe_load(SCHEMA))


@pytest.mark.parametrize(
    "written, unquoted, where",
    [
        ('- name: "OFF"', "- name: OFF", "enum 'Mode' value[0]"),
        ("- name: Pair", "- name: yes", "struct 'True'"),
        ("- name: Count", "- name: 1", "struct 'Pair' field[0]"),
        ("  - Guest", "  - on", "roles[0]"),
        ("- name: Level", "- name: null", "item 'None'"),
    ],
)
def test_names_yaml_reads_as_non_strings_are_rejected(written, unquoted, where):
    with pytest.raises(ValueError, match=re.escape(f"{where}: name must be")):
        validate(yaml.safe_load(SCHEMA.replace(written, unquoted)))


@pytest.mark.parametrize("storage", ["PERSISTENT", "TOFU"])
def test_a_backend_is_accepted_on_stored_items(storage):
    schema = SCHEMA.replace("storage: EPHEMERAL", f"storage: {storage}")
    validate(yaml.safe_load(schema + "    backend: secure\n"))


def test_a_backend_is_rejected_on_ephemeral_items():
    with pytest.raises(
        ValueError,
        match=re.escape("item 'Level': 'backend' requires storage PERSISTENT or TOFU"),
    ):
        validate(yaml.safe_load(SCHEMA + "    backend: secure\n"))


def test_a_backend_name_must_be_a_c_identifier():
    schema = SCHEMA.replace("storage: EPHEMERAL", "storage: PERSISTENT")
    with pytest.raises(
        ValueError, match=re.escape("'backend' must be a valid C identifier")
    ):
        validate(yaml.safe_load(schema + "    backend: secure-element\n"))
