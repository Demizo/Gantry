from resource_check.cfg import build_cfg
from resource_check.parser import iter_function_definitions, parse_source


def _cfg_of(source: str):
    tree = parse_source(source.encode())
    funcs = list(iter_function_definitions(tree.root_node))
    return build_cfg(funcs[0])


def _block_calling(cfg, call_text: bytes):
    return next(b for b in cfg.blocks if b.calls and b.calls[0].text == call_text)


def test_every_block_reachable_from_entry():
    cfg = _cfg_of("""
        int f(int x) {
            if (x) {
                foo();
            } else {
                bar();
            }
            baz();
            return 0;
        }
    """)
    seen, pending = set(), [cfg.entry]
    while pending:
        block = pending.pop()
        if block.id not in seen:
            seen.add(block.id)
            pending.extend(block.successors)
    assert seen == {block.id for block in cfg.blocks}


def test_forward_goto_is_resolved():
    cfg = _cfg_of("""
        int f(int x) {
            if (x) {
                goto out;
            }
            foo();
        out:
            bar();
            return 0;
        }
    """)
    bar_block = _block_calling(cfg, b"bar()")
    assert any(not b.calls and bar_block in b.successors for b in cfg.blocks)


def test_backward_goto_is_resolved():
    cfg = _cfg_of("""
        int f(int x) {
        retry:
            foo();
            if (x) {
                goto retry;
            }
            return 0;
        }
    """)
    foo_block = _block_calling(cfg, b"foo()")
    assert any(not b.calls and foo_block in b.successors for b in cfg.blocks)


def test_switch_dispatch_has_n_plus_one_successors_with_default():
    cfg = _cfg_of("""
        int f(int x) {
            switch (x) {
                case 1:
                    foo();
                    break;
                case 2:
                    bar();
                    break;
                default:
                    baz();
            }
            return 0;
        }
    """)
    assert len(cfg.entry.successors) == 3


def test_switch_dispatch_has_n_plus_one_successors_without_default():
    cfg = _cfg_of("""
        int f(int x) {
            switch (x) {
                case 1:
                    foo();
                    break;
                case 2:
                    bar();
                    break;
            }
            return 0;
        }
    """)
    assert len(cfg.entry.successors) == 3


def test_switch_fallthrough_is_sequential_edge():
    cfg = _cfg_of("""
        int f(int x) {
            switch (x) {
                case 1:
                case 2:
                    foo();
                    break;
                default:
                    bar();
            }
            return 0;
        }
    """)
    foo_block = _block_calling(cfg, b"foo()")
    assert any(not b.calls and b.successors == [foo_block] for b in cfg.blocks)


def test_break_in_switch_in_loop_targets_switch_not_loop():
    cfg = _cfg_of("""
        int f(int x) {
            while (x) {
                switch (x) {
                    case 1:
                        mark_break();
                        break;
                }
                after_switch();
            }
            return 0;
        }
    """)
    loop_cond = cfg.entry.successors[0]
    break_block = _block_calling(cfg, b"mark_break()")
    after_switch = _block_calling(cfg, b"after_switch()")

    assert break_block.successors == [after_switch]
    assert after_switch is not loop_cond


def test_continue_in_loop_targets_condition_recheck():
    cfg = _cfg_of("""
        int f(int x) {
            while (x) {
                if (x) {
                    continue;
                }
                foo();
            }
            return 0;
        }
    """)
    loop_cond = cfg.entry.successors[0]
    assert any(not b.calls and b.successors == [loop_cond] for b in cfg.blocks)


def test_loop_body_has_skip_edge_and_back_edge():
    cfg = _cfg_of("""
        int f(int x) {
            while (x) {
                foo();
            }
            return 0;
        }
    """)
    condition_block = cfg.entry.successors[0]
    body_block = _block_calling(cfg, b"foo()")
    assert body_block in condition_block.successors
    assert condition_block in body_block.successors
    after_targets = [s for s in condition_block.successors if s is not body_block]
    assert len(after_targets) == 1


def test_do_while_runs_body_before_first_condition_check():
    cfg = _cfg_of("""
        int f(int x) {
            do {
                foo();
            } while (x);
            return 0;
        }
    """)
    body_block = _block_calling(cfg, b"foo()")
    assert cfg.entry.successors == [body_block]
    condition_block = body_block.successors[0]
    assert body_block in condition_block.successors
    after_targets = [s for s in condition_block.successors if s is not body_block]
    assert len(after_targets) == 1


def test_nested_loop_break_targets_inner_loop_only():
    cfg = _cfg_of("""
        int f(int x) {
            while (x) {
                while (x) {
                    inner_break();
                    break;
                }
                after_inner();
            }
            after_outer();
            return 0;
        }
    """)
    outer_cond = cfg.entry.successors[0]
    break_block = _block_calling(cfg, b"inner_break()")
    after_inner = _block_calling(cfg, b"after_inner()")
    after_outer = _block_calling(cfg, b"after_outer()")

    assert break_block.successors == [after_inner]
    assert after_inner is not outer_cond
    assert after_outer not in break_block.successors


def test_nested_loop_continue_targets_inner_loop_only():
    cfg = _cfg_of("""
        int f(int x) {
            while (x) {
                while (x) {
                    if (x) {
                        continue;
                    }
                    inner_body();
                }
                after_inner();
            }
            return 0;
        }
    """)
    inner_body = _block_calling(cfg, b"inner_body()")
    inner_cond = inner_body.successors[0]
    assert any(not b.calls and b.successors == [inner_cond] for b in cfg.blocks)


def test_goto_can_exit_a_loop_bypassing_its_normal_edges():
    cfg = _cfg_of("""
        int f(int x) {
            while (x) {
                if (x) {
                    goto done;
                }
                foo();
            }
            bar();
        done:
            baz();
            return 0;
        }
    """)
    baz_block = _block_calling(cfg, b"baz()")
    assert any(not b.calls and b.successors == [baz_block] for b in cfg.blocks)


def test_multiple_return_points_all_reachable():
    cfg = _cfg_of("""
        int f(int x) {
            if (x == 1) {
                return 1;
            } else if (x == 2) {
                return 2;
            } else {
                return 3;
            }
        }
    """)
    return_blocks = [b for b in cfg.blocks if b.is_return]
    assert len(return_blocks) == 3


def test_reaching_the_end_of_the_body_returns():
    cfg = _cfg_of("""
        void f(int x) {
            if (x) {
                return;
            }
            foo();
        }
    """)
    return_nodes = [block.return_node.text for block in cfg.blocks if block.is_return]
    assert return_nodes == [b"return;", b"}"]


def test_if_records_condition_and_targets():
    cfg = _cfg_of("""
        int f(int x) {
            if (check(x)) {
                foo();
            } else {
                bar();
            }
            return 0;
        }
    """)
    branch = next(b.branch for b in cfg.blocks if b.branch is not None)
    assert branch.condition.text == b"(check(x))"
    assert branch.true_target is _block_calling(cfg, b"foo()")
    assert branch.false_target is _block_calling(cfg, b"bar()")


def test_if_without_else_branches_to_the_join_block():
    cfg = _cfg_of("""
        int f(int x) {
            if (check(x)) {
                return 1;
            }
            bar();
            return 0;
        }
    """)
    branch = next(b.branch for b in cfg.blocks if b.branch is not None)
    assert branch.true_target.is_return is False
    assert branch.false_target is _block_calling(cfg, b"bar()")


def test_else_if_chain_records_a_branch_per_condition():
    cfg = _cfg_of("""
        int f(int x) {
            if (a(x)) {
                foo();
            } else if (b(x)) {
                bar();
            }
            return 0;
        }
    """)
    conditions = sorted(
        b.branch.condition.text for b in cfg.blocks if b.branch is not None
    )
    assert conditions == [b"(a(x))", b"(b(x))"]


def test_preprocessor_arms_are_alternatives():
    cfg = _cfg_of("""
        int f(int x) {
            before();
        #if A
            first();
        #elif B
            second();
        #else
            third();
        #endif
            after();
            return 0;
        }
    """)
    before = _block_calling(cfg, b"before()")
    arms = [_block_calling(cfg, call) for call in (b"first()", b"second()", b"third()")]
    after = _block_calling(cfg, b"after()")

    assert before.successors == arms
    assert all(arm.successors == [after] for arm in arms)


def test_preprocessor_conditional_without_else_can_skip_its_arm():
    cfg = _cfg_of("""
        int f(int x) {
            before();
        #ifdef A
            return 1;
        #endif
            after();
            return 0;
        }
    """)
    before = _block_calling(cfg, b"before()")
    after = _block_calling(cfg, b"after()")
    arm = next(block for block in before.successors if block is not after)

    assert after in before.successors
    assert arm.successors[0].is_return


def test_an_unrolled_loop_enters_its_second_pass_from_the_first():
    tree = parse_source(b"int f(int x) { while (x) { foo(); } return 0; }")
    cfg = build_cfg(next(iter_function_definitions(tree.root_node)), unroll_loops=True)
    first, second = [
        block for block in cfg.blocks if block.calls and block.calls[0].text == b"foo()"
    ]
    (second_condition,) = first.successors

    assert second in second_condition.successors
    assert second.successors == [second_condition]
