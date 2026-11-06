/** @releases * held on-success */
#define QUEUE_PUT(queue, data, held) k_msgq_put(queue, data, K_NO_WAIT)

/** @releases net_buf buf on-non-null */
struct net_buf* forward(struct net_buf* buf);

/** @releases memory held on-success */
int give(void* held);

/** @releases * held on-success */
int give_any(void* held);

void reset(int* value);

int clean_released_by_the_queue_or_on_its_failure(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    if (QUEUE_PUT(&queue, &block, block) != 0)
    {
        MEM_UNREF(&block);
        return -ENOBUFS;
    }
    return 0;
}

int kept_when_the_queue_refuses(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    if (QUEUE_PUT(&queue, &block, block) != 0)
    {
        log_drop();
    }
    return 0; // LEAK: block
}

int clean_tested_through_a_result_variable(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    int ret = QUEUE_PUT(&queue, &block, block);
    if (ret != SUCCESS)
    {
        MEM_UNREF(&block);
    }
    return ret;
}

int clean_retried_after_the_queue_refused(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    if (QUEUE_PUT(&queue, &block, block) != 0)
    {
        if (QUEUE_PUT(&queue, &block, block) != 0)
        {
            MEM_UNREF(&block);
        }
    }
    return 0;
}

int clean_queued_in_a_message(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    struct msg msg = { .block = block };
    if (QUEUE_PUT(&queue, &msg, block) != 0)
    {
        MEM_UNREF(&block);
    }
    return 0;
}

int released_again_after_the_queue_took_it(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    if (QUEUE_PUT(&queue, &block, block) != 0)
    {
        MEM_UNREF(&block);
        return -ENOBUFS;
    }
    MEM_UNREF(&block); // RELEASED TWICE: block
    return 0;
}

int untested_queue_put(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    QUEUE_PUT(&queue, &block, block); // POLICY ERROR: QUEUE_PUT
    return 0;
}

void clean_forwarded_or_dropped(struct net_buf_pool* pool)
{
    struct net_buf* buf = net_buf_alloc(pool, K_NO_WAIT);
    if (buf == NULL)
    {
        return;
    }
    if (forward(buf) == NULL)
    {
        net_buf_unref(buf);
    }
}

/** @releases memory block on-success */
int clean_queues_what_it_promises_to_release_on_success(void* block)
{
    if (QUEUE_PUT(&queue, &block, block) != 0)
    {
        return -ENOBUFS;
    }
    return 0;
}

/** @releases memory block on-success */
int keeps_what_it_promises_to_release_on_success(void* block, int flag)
{
    if (flag)
    {
        return -EINVAL;
    }
    return 0; // LEAK: block
}

int clean_queued_in_a_message_inside_a_loop(int count)
{
    for (int i = 0; i < count; i++)
    {
        void* block = NULL;
        if (MEM_ALLOC(4, &block))
        {
            return -1;
        }
        struct msg msg = { .block = block };
        if (QUEUE_PUT(&queue, &msg, block) != 0)
        {
            MEM_UNREF(&block);
        }
    }
    return 0;
}

/** @releases memory block on-success */
int released_before_a_failure_return(void* block, int flag)
{
    if (flag)
    {
        MEM_UNREF(&block);
        return -EINVAL; // RELEASED BEFORE FAILURE: block
    }
    PASS_OWNERSHIP(block);
    return 0;
}

int used_after_the_queue_took_its_message(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    struct msg msg = { .block = block };
    if (QUEUE_PUT(&queue, &msg, block) != 0)
    {
        MEM_UNREF(&block);
        return -ENOBUFS;
    }
    use(block); // USED AFTER RELEASE: block
    return 0;
}

int untested_in_a_loop_condition(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    while (QUEUE_PUT(&queue, &block, block) != 0) // POLICY ERROR: QUEUE_PUT
    {
        MEM_UNREF(&block);
        return -ENOBUFS;
    }
    return 0;
}

int clean_members_read_after_the_queue_took_the_message(uint32_t request, const struct peer* peer)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    struct msg msg = { .block = block, .request = request, .peer = peer };
    if (QUEUE_PUT(&queue, &msg, block) != 0)
    {
        MEM_UNREF(&block);
        return -ENOBUFS;
    }
    log_request(request, peer);
    return 0;
}

int message_put_without_naming_what_it_carries(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    struct msg msg = { .block = block };
    if (QUEUE_PUT(&queue, &msg, msg) != 0)
    {
        MEM_UNREF(&block);
        return -ENOBUFS;
    }
    return 0; // LEAK: block
}

/** @releases memory buf on-success */
int clean_returns_the_result_of_a_failed_hand_off(void* buf)
{
    int ret = give(buf);
    if (ret != 0)
    {
        log_drop();
        return ret;
    }
    return 0;
}

/** @releases memory buf on-success */
int releases_before_returning_the_result_of_a_failed_hand_off(void* buf)
{
    int ret = give(buf);
    if (ret != 0)
    {
        MEM_UNREF(&buf);
        return ret; // RELEASED BEFORE FAILURE: buf
    }
    return 0;
}

/** @releases memory buf on-success */
int clean_passes_its_release_through(void* buf, int flag)
{
    if (flag)
    {
        return -EINVAL;
    }
    return give(buf);
}

/** @releases memory buf on-success */
int returns_success_before_passing_its_release_through(void* buf, int flag)
{
    if (flag)
    {
        return 0; // LEAK: buf
    }
    return give(buf);
}

/** @releases memory buf */
int returns_a_release_it_promised_unconditionally(void* buf)
{
    return give(buf); // POLICY ERROR: give
}

/** @releases memory other on-success */
int returns_a_borrowed_result_from_the_join_after_success(void* other, void* borrowed)
{
    int ret = give(borrowed);
    if (ret == 0)
    {
        log_drop();
    }
    return ret; // LEAK: other
}

// Only a return on the failure arm itself is a failure return, so the join's `return ret` must have released `other`.
/** @releases memory other on-success */
int releases_on_success_and_returns_the_result_from_the_join(void* other, void* borrowed)
{
    int ret = give(borrowed);
    if (ret == 0)
    {
        MEM_UNREF(&other);
    }
    return ret; // LEAK: other
}

/** @releases memory buf on-success */
int returns_a_result_changed_on_the_failure_arm(void* buf)
{
    int ret = give(buf);
    if (ret != 0)
    {
        reset(&ret);
        return ret; // LEAK: buf
    }
    return 0;
}

/** @releases memory buf on-success */
int clean_passes_a_release_of_any_class_through(void* buf)
{
    return give_any(buf);
}
