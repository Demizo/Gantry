import shutil
import subprocess
from pathlib import Path

import pytest

from resource_check.annotations import load_annotations
from resource_check.checker import BUNDLED_ANNOTATIONS, check_file, iter_c_files
from resource_check.parser import make_parser

REPO = Path(__file__).resolve().parents[2]
INCLUDE = REPO / "include"
LIB = REPO / "lib"
SAMPLE_SRC = REPO / "samples" / "example_app" / "src"
SAMPLE_INC = REPO / "samples" / "example_app" / "inc"
CONTROLLER_SRC = REPO / "samples" / "stow_peers" / "controller" / "src"
PEERS_INC = REPO / "samples" / "stow_peers" / "common" / "inc"
STOW_SCHEMA = REPO / "tests" / "stow" / "stow.yaml"


def _annotations_with(include_dir: Path):
    """Annotations from the same places as `just check`, the checked trees included."""
    registry, findings = load_annotations(
        [BUNDLED_ANNOTATIONS, include_dir, SAMPLE_INC, LIB, SAMPLE_SRC, PEERS_INC]
    )
    assert findings == []
    return registry


@pytest.fixture(scope="module")
def library_annotations():
    return _annotations_with(INCLUDE)


def _check_tree(root: Path, annotations) -> list:
    parser = make_parser()
    return [
        f for path in iter_c_files(root) for f in check_file(path, annotations, parser)
    ]


def _check_mutated(tmp_path, annotations, source: Path, old: str, new: str) -> list:
    parser = make_parser()
    assert check_file(source, annotations, parser) == []
    text = source.read_text()
    assert text.count(old) == 1
    mutated = tmp_path / source.name
    mutated.write_text(text.replace(old, new))
    return check_file(mutated, annotations, parser)


def test_removing_a_pass_ownership_marker_is_reported(tmp_path, library_annotations):
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_runtime.c",
        "PASS_OWNERSHIP(buf);",
        "",
    )

    assert any(
        "'buf'" in finding.text and "not released" in finding.text
        for finding in findings
    )


def test_dropping_a_hand_off_to_the_caller_is_reported(tmp_path, library_annotations):
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "cobs_framer.c",
        "*output = out;",
        "",
    )

    assert any(
        "'out'" in finding.text and "not released" in finding.text
        for finding in findings
    )


def test_keeping_a_value_from_the_type_interface_is_reported(
    tmp_path, library_annotations
):
    set_value = "ret = item->interface->set(item->value_ptr, decoded_value);"
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_storage.c",
        f"{set_value}\n    item->interface->release(&decoded_value);",
        set_value,
    )

    assert any(
        "'decoded_value'" in finding.text and "not released" in finding.text
        for finding in findings
    )


def test_keeping_a_message_the_queue_refused_is_reported(tmp_path, library_annotations):
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_runtime.c",
        'queue full");\n        net_buf_unref(held);',
        'queue full");',
    )

    assert any("'held'" in f.text and "not released" in f.text for f in findings)


def test_keeping_an_event_the_queue_refused_is_reported(tmp_path, library_annotations):
    drop = 'LOG_WRN("Failed to queue message event; dropping %u bytes", len);'
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        SAMPLE_SRC / "ble_interface.c",
        f"{drop}\n        event_unref(event);",
        drop,
    )

    assert any(
        "'event'" in finding.text and "not released" in finding.text
        for finding in findings
    )


def test_keeping_a_buffer_the_event_refused_is_reported(tmp_path, library_annotations):
    drop = 'LOG_WRN("Failed to allocate rx event: %d", ret);'
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        SAMPLE_SRC / "ble_interface.c",
        f"{drop}\n        net_buf_unref(buf);",
        drop,
    )

    assert any(
        "'buf'" in finding.text and "not released" in finding.text
        for finding in findings
    )


def test_keeping_an_event_whose_message_the_queue_refused_is_reported(
    tmp_path, library_annotations
):
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_runtime.c",
        "EVENT_UNREF(event);\n        return -ENOBUFS;",
        "return -ENOBUFS;",
    )

    assert any(
        "'event'" in finding.text and "not released" in finding.text
        for finding in findings
    )


def test_breaking_a_release_promise_is_reported(tmp_path, library_annotations):
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_runtime.c",
        "        release_buf(buf);\n    }\n    return ret;",
        "    }\n    return ret;",
    )

    assert any(
        "'buf'" in finding.text and "not released" in finding.text
        for finding in findings
    )


def test_discarding_an_allocation_is_reported(tmp_path, library_annotations):
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_client_verify.c",
        "void* expected = MEM_ALLOC(len);",
        "MEM_ALLOC(len);",
    )

    assert any("MEM_ALLOC" in f.text and "must be assigned" in f.text for f in findings)


def test_allocating_over_a_held_block_is_reported(tmp_path, library_annotations):
    alloc = (
        "ids_copy = MEM_ALLOC(req->count * sizeof(uint16_t));\n"
        "        if (ids_copy == NULL)\n"
        "        {\n"
        "            EVENT_UNREF(result);\n"
        "            return -ENOBUFS;\n"
        "        }\n"
    )
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_client.c",
        alloc,
        f"{alloc}        {alloc}",
    )

    assert any(
        "'ids_copy'" in finding.text and "while it may still hold" in finding.text
        for finding in findings
    )


def test_an_event_left_unreleased_on_one_path_is_reported(
    tmp_path, library_annotations
):
    unref = "EVENT_UNREF(handle_event);\n            EVENT_UNREF(copy_event);\n            return;"
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow.c",
        unref,
        unref.replace("EVENT_UNREF(copy_event);\n            ", ""),
    )

    assert any("'copy_event'" in f.text and "not released" in f.text for f in findings)


def test_sending_an_outgoing_message_twice_is_reported(tmp_path, library_annotations):
    send = "ret = stow_outgoing_send(&out);"
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_server.c",
        f"&out.writer);\n    {send}",
        f"&out.writer);\n    (void)stow_outgoing_send(&out);\n    {send}",
    )

    assert any("'out' released twice" in f.text for f in findings)


def test_an_outgoing_message_neither_sent_nor_dropped_is_reported(
    tmp_path, library_annotations
):
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_server.c",
        "stow_outgoing_drop(&out);",
        "",
    )

    assert any("'out'" in f.text and "not released" in f.text for f in findings)


def test_keeping_the_buffer_of_a_dropped_entry_is_reported(
    tmp_path, library_annotations
):
    drop = 'LOG_WRN("Dropped an entry queued for a session that closed");'
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_runtime.c",
        f"{drop}\n        release_buf(buf);",
        drop,
    )

    assert any("'buf'" in f.text and "not released" in f.text for f in findings)


def test_a_loop_path_that_skips_handing_back_an_input_is_reported(
    tmp_path, library_annotations
):
    done = "        stow_runtime_done(&input);\n"
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_server.c",
        done,
        "        if (input.kind == STOW_RUNTIME_WORK)\n"
        "        {\n"
        "            continue;\n"
        "        }\n" + done,
    )

    assert any("'input'" in f.text for f in findings)


def test_a_loop_that_declares_a_held_peer_again_is_reported(
    tmp_path, library_annotations
):
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        CONTROLLER_SRC / "main.c",
        "stow_client_peer_unref(sensor);",
        "",
    )

    assert any("'sensor' declared again" in f.text for f in findings)


def test_handing_back_an_input_twice_is_reported(tmp_path, library_annotations):
    done = "        stow_runtime_done(&input);\n"
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_server.c",
        done,
        done + done,
    )

    assert any("'input' released twice" in f.text for f in findings)


def test_keeping_a_set_entry_is_reported(tmp_path, library_annotations):
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_server.c",
        "ret = apply(session, &entry);\n            stow_msg_entry_release(&entry);",
        "ret = apply(session, &entry);",
    )

    assert any("'entry'" in f.text and "not released" in f.text for f in findings)


def test_leaving_a_client_call_unfinished_is_reported(tmp_path, library_annotations):
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        LIB / "stow" / "stow_client.c",
        "complete_request(peer, slot, err, &reader, &msg);\n        return;",
        "return;",
    )

    assert any("'slot'" in f.text and "not released" in f.text for f in findings)


def test_removing_the_release_annotation_is_reported(tmp_path):
    include = tmp_path / "include"
    shutil.copytree(INCLUDE, include)
    memory_h = include / "gantry" / "memory.h"
    memory_h.write_text(memory_h.read_text().replace(" * @releases memory data\n", ""))

    findings = _check_tree(LIB, _annotations_with(include))

    assert findings
    assert all("was not released" in f.text for f in findings)


def test_removing_the_pass_ownership_annotation_is_reported(tmp_path):
    include = tmp_path / "include"
    shutil.copytree(INCLUDE, include)
    ownership_h = include / "gantry" / "ownership.h"
    ownership_h.write_text(ownership_h.read_text().replace(" * @releases * data\n", ""))

    findings = _check_tree(LIB, _annotations_with(include))

    assert findings


@pytest.fixture(scope="module")
def stow_template_output(tmp_path_factory) -> Path:
    """The Stow template rendered for `tests/stow`, whose schema has a field of every kind, STRUCT and BUFFER included."""
    output = tmp_path_factory.mktemp("stow_gen")
    for generated in ("inc", "src"):
        (output / generated / "stow").mkdir(parents=True)
    subprocess.run(
        [
            *("uv", "run", "--package", "stow-gen", "stow-gen", "items"),
            *("--yaml", str(STOW_SCHEMA), "--output-dir", str(output)),
        ],
        cwd=REPO,
        check=True,
        capture_output=True,
    )
    return output / "src" / "stow"


def test_the_stow_template_output_is_clean(stow_template_output, library_annotations):
    assert _check_tree(stow_template_output, library_annotations) == []


def test_removing_a_marker_from_the_stow_template_output_is_reported(
    tmp_path, stow_template_output, library_annotations
):
    findings = _check_mutated(
        tmp_path,
        library_annotations,
        stow_template_output / "generated_struct_TestStruct.c",
        "PASS_OWNERSHIP(struct_value);",
        "",
    )

    assert any(
        "'struct_value'" in finding.text and "not released" in finding.text
        for finding in findings
    )
