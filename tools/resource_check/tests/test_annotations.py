from pathlib import Path

import pytest

from resource_check.annotations import Annotations, Tag, load_annotations, scan_source


def _scan(source: str):
    return scan_source(source.encode(), "t.h")


def _only_spec(source: str):
    scan = _scan(source)
    assert scan.findings == []
    assert len(scan.specs) == 1
    return scan.specs[0]


def test_function_declaration_tags():
    spec = _only_spec("""
        /**
         * @acquires memory block_ptr on-success
         * @param[out] block_ptr destination
         */
        int mem_alloc(size_t size, void** block_ptr);
    """)
    assert spec.name == "mem_alloc"
    assert spec.params == ("size", "block_ptr")
    assert spec.acquires == [Tag("acquires", "memory", "block_ptr", "on-success")]
    assert spec.releases == []


def test_single_line_comment_and_function_definition():
    spec = _only_spec("""
        /** @releases memory block_ptr */
        static void drop(void** block_ptr) { }
    """)
    assert spec.name == "drop"
    assert spec.releases == [Tag("releases", "memory", "block_ptr")]


def test_several_tags_on_one_function():
    spec = _only_spec("""
        /**
         * @releases memory old_block
         * @acquires memory new_block on-non-null
         */
        int swap(void* old_block, void** new_block);
    """)
    assert {t.kind for t in spec.tags} == {"acquires", "releases"}


def test_conditional_release():
    scan = _scan("""
        /** @releases * held on-success */
        #define MSGQ_PUT_OWNED(msgq, data, held) k_msgq_put(msgq, data, K_NO_WAIT)
        /** @releases net_buf buf on-non-null */
        struct net_buf* forward(struct net_buf* buf);
    """)
    assert scan.findings == []
    put, forward = scan.specs
    assert put.releases == [Tag("releases", "*", "held", "on-success")]
    assert forward.releases == [Tag("releases", "net_buf", "buf", "on-non-null")]


def test_function_pointer_typedef_tags():
    scan = _scan("""
        /** @releases net_buf frame on-success */
        typedef int (*write_fn)(struct net_buf* frame, void* user_data);
        typedef void (*untagged_fn)(void* data);
    """)
    assert scan.findings == []
    assert scan.specs == []
    (write,) = scan.typedefs
    assert write.name == "write_fn"
    assert write.params == ("frame", "user_data")
    assert write.releases == [Tag("releases", "net_buf", "frame", "on-success")]


def test_conflicting_typedef_tags_are_reported():
    first, second = (
        _scan(
            f"/** @releases {resource_class} p */\ntypedef void (*f)(void* p);"
        ).typedefs[0]
        for resource_class in ("net_buf", "memory")
    )
    registry = Annotations()
    assert registry.add_typedef(first) is None
    assert "tags on typedef 'f' conflict" in registry.add_typedef(second).text


def test_object_like_and_function_like_macros():
    scan = _scan("""
        /** @releases * data */
        #define PASS_OWNERSHIP(data)
        /** @acquires irq return */
        #define LOCK irq_lock
    """)
    assert scan.findings == []
    pass_ownership, lock = scan.specs
    assert pass_ownership.params == ("data",)
    assert pass_ownership.releases == [Tag("releases", "*", "data")]
    assert lock.params == ()
    assert lock.acquires == [Tag("acquires", "irq", "return")]
    assert pass_ownership.marker
    assert not lock.marker


def test_return_target_on_value_returning_and_pointer_returning_functions():
    scan = _scan("""
        /** @acquires irq return */
        unsigned int irq_lock(void);
        /** @acquires net_buf return on-non-null */
        struct net_buf* net_buf_alloc(struct net_buf_pool* pool, k_timeout_t timeout);
        /** @acquires heap return on-non-null */
        void* heap_alloc(size_t n);
    """)
    assert scan.findings == []
    assert [s.name for s in scan.specs] == ["irq_lock", "net_buf_alloc", "heap_alloc"]


def test_tags_inside_preprocessor_conditionals():
    scan = _scan("""
        #ifdef CONFIG_X
        /** @releases memory p */
        void a(void* p);
        #else
        /** @releases memory p */
        void b(void* p);
        #endif
    """)
    assert scan.findings == []
    assert [s.name for s in scan.specs] == ["a", "b"]


def test_comments_without_tags_are_ignored():
    scan = _scan("""
        /** Mentions @acquires in prose. */
        int f(void);
        // plain comment
        int g(void);
    """)
    assert scan.specs == []
    assert scan.findings == []


def test_unnamed_and_variadic_parameters_keep_argument_positions():
    spec = _only_spec("""
        /** @releases memory p */
        void f(int, void* p, ...);
    """)
    assert spec.arg_index("p") == 1


def test_function_pointer_field_tags():
    scan = _scan("""
        struct codec {
            /** @acquires memory out_value on-success */
            int (*get)(void* src, data_value_t* out_value);
            /** @acquires net_buf return */
            struct net_buf* (*take)(void);
            int (*encode)(data_value_t value); /**< untagged */
        };
    """)
    assert scan.findings == []
    assert scan.specs == []
    get, take = scan.fields
    assert get.name == "get"
    assert get.params == ("src", "out_value")
    assert get.acquires == [Tag("acquires", "memory", "out_value", "on-success")]
    assert take.acquires == [Tag("acquires", "net_buf", "return")]


def test_function_pointer_field_targets_are_its_parameters():
    scan = _scan("""
        struct codec {
            /** @releases memory nope */
            void (*release)(data_value_t* value);
        };
    """)
    assert scan.fields == []
    assert "'nope' is not a parameter of 'release'" in scan.findings[0].text


def test_tag_on_a_field_that_is_not_a_function_pointer_is_an_error():
    scan = _scan("""
        struct codec {
            /** @releases memory value */
            data_value_t* value;
        };
    """)
    assert scan.fields == []
    assert "not followed by" in scan.findings[0].text


def test_fields_and_functions_of_one_name_do_not_collide():
    registry = Annotations()
    field = _scan("""
        struct codec {
            /** @releases memory value */
            void (*release)(data_value_t* value);
        };
    """).fields[0]
    function = _only_spec("""
        /** @releases * block */
        static void release(void* block);
    """)

    assert registry.add_field(field) is None
    assert registry.add(function) is None
    assert registry.get("release") == function
    assert registry.get_field("release") == field


@pytest.mark.parametrize(
    ("other", "message"),
    [
        (
            "/** @releases * value */\nvoid (*release)(data_value_t* value);",
            "conflict with the tags",
        ),
        (
            "/** @releases memory value */\nvoid (*release)(void* item, data_value_t* value);",
            "different parameter position",
        ),
    ],
)
def test_same_named_fields_must_match(other, message):
    registry = Annotations()
    first = _scan("""
        struct codec {
            /** @releases memory value */
            void (*release)(data_value_t* value);
        };
    """).fields[0]
    second = _scan(f"struct custom {{\n{other}\n}};").fields[0]

    assert registry.add_field(first) is None
    conflict = registry.add_field(second)
    assert conflict is not None
    assert "ANNOTATION ERROR" in conflict.text
    assert message in conflict.text


def test_same_named_fields_with_matching_tags_and_positions_agree():
    registry = Annotations()
    first = _scan("""
        struct codec {
            /** @acquires memory out_value on-success */
            int (*get)(void* src, data_value_t* out_value);
        };
    """).fields[0]
    second = _scan("""
        struct custom {
            /** @acquires memory out_value on-success */
            int (*get)(const struct item* item, data_value_t* out_value);
        };
    """).fields[0]

    assert registry.add_field(first) is None
    assert registry.add_field(second) is None


@pytest.mark.parametrize(
    ("source", "message"),
    [
        (
            "/** @releases memory nope */\nvoid f(void* p);",
            "'nope' is not a parameter of 'f'",
        ),
        (
            "/** @acquires memory return */\nvoid f(void);",
            "'return' target on void function 'f'",
        ),
        (
            "/** @releases memory return */\nvoid* f(void);",
            "'return' is not a valid @releases target",
        ),
        (
            "/** @acquires memory p */\nstruct s { int a; };",
            "not followed by a function or macro",
        ),
        (
            "/** @acquires memory p */\nint x = 3;",
            "not followed by a function or macro",
        ),
        ("/** @acquires memory p */\n", "not followed by a function or macro"),
        (
            "/** @releases memory p */\ntypedef int count_t;",
            "not followed by a function or macro",
        ),
        (
            "/** @releases memory nope */\ntypedef void (*f)(void* p);",
            "'nope' is not a parameter of 'f'",
        ),
        ("/** @acquires * p */\nvoid f(void** p);", "'*' is only valid on @releases"),
        (
            "/** @acquires memory p sometimes */\nvoid f(void** p);",
            "unknown modifier 'sometimes'",
        ),
        (
            "/** @releases memory p sometimes */\nvoid f(void* p);",
            "unknown modifier 'sometimes'",
        ),
        ("/** @acquires memory */\nvoid f(void** p);", "malformed tag"),
        ("/** @releases memory p extra words */\nvoid f(void* p);", "malformed tag"),
        ("/** @acquires 9lives p */\nvoid f(void** p);", "not a valid resource class"),
        ("/** @acquires memory p->q */\nvoid f(void** p);", "not a parameter name"),
        (
            "/**\n * @acquires memory p\n * @acquires irq p\n */\nvoid f(void** p);",
            "@acquires 'p' conflicts with the tag on line 2",
        ),
        (
            "/**\n * @acquires memory p on-success\n * @acquires memory p\n */\nvoid f(void** p);",
            "conflicts with the tag on line 2",
        ),
    ],
)
def test_validation_errors(source, message):
    scan = _scan(source)
    assert len(scan.findings) >= 1
    assert message in scan.findings[0].text
    assert scan.findings[0].text.startswith("[t.h:")
    assert "ANNOTATION ERROR" in scan.findings[0].text
    assert scan.specs == []


def test_validation_error_reports_the_tag_line():
    scan = _scan(
        "int a;\n\n/**\n * brief\n * @releases memory nope\n */\nvoid f(void* p);"
    )
    assert scan.findings[0].line == 5


def test_stacked_tag_comments_report_the_detached_one():
    scan = _scan("""
        /** @releases memory p */
        /** more docs */
        void f(void* p);
    """)
    assert len(scan.findings) == 1
    assert "not followed by" in scan.findings[0].text


def test_duplicate_identical_tags_are_not_a_conflict():
    spec = _only_spec("""
        /**
         * @releases memory p
         * @releases memory p
         */
        void f(void* p);
    """)
    assert len(spec.tags) == 1


def test_registry_accepts_identical_redeclaration_and_rejects_different_tags():
    registry = Annotations()
    decl = _only_spec("/** @releases memory p */\nvoid f(void* p);")
    again = _only_spec("/** @releases memory p */\nvoid f(void* p) { }")
    different = _only_spec("/** @releases * p */\nvoid f(void* p);")

    assert registry.add(decl) is None
    assert registry.add(again) is None
    conflict = registry.add(different)
    assert conflict is not None
    assert "conflict" in conflict.text


def test_load_annotations_reads_directories_and_files(tmp_path: Path):
    (tmp_path / "a.h").write_text("/** @releases memory p */\nvoid a(void* p);")
    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "b.h").write_text("/** @releases memory p */\nvoid b(void* p);")
    (tmp_path / "ignored.c").write_text("/** @releases memory p */\nvoid c(void* p);")
    extra = tmp_path / "extra.txt"
    extra.write_text("/** @releases memory p */\nvoid d(void* p);")

    registry, findings = load_annotations([tmp_path, extra])

    assert findings == []
    assert registry.get("a") and registry.get("b") and registry.get("d")
    assert registry.get("c") is None


def test_load_annotations_reports_conflicts_across_files(tmp_path: Path):
    (tmp_path / "a.h").write_text("/** @releases memory p */\nvoid f(void* p);")
    (tmp_path / "b.h").write_text("/** @releases irq p */\nvoid f(void* p);")

    _, findings = load_annotations([tmp_path])

    assert len(findings) == 1
    assert "b.h" in findings[0].text
    assert "a.h" in findings[0].text
