/** @releases * data on-success */
#define QUEUE_PUT(queue, data, timeout) k_msgq_put(queue, data, timeout)

int marked_after_the_queue_may_have_taken_it(void)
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
    PASS_OWNERSHIP(block); // MARKER AFTER RELEASE: block
    return 0;
}

int marked_after_a_release_on_one_path(int flag)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    if (flag)
    {
        MEM_UNREF(&block);
    }
    PASS_OWNERSHIP(block); // MARKER AFTER RELEASE: block
    return 0;
}

int clean_marked_on_the_path_it_describes(struct holder* holder, int flag)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    if (flag)
    {
        MEM_UNREF(&block);
        return 1;
    }
    holder->block = block;
    PASS_OWNERSHIP(block);
    return 0;
}

/** @acquires memory out */
int marked_after_a_hand_off_to_its_own_target(void** out)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    *out = block;
    PASS_OWNERSHIP(block); // MARKER AFTER RELEASE: block
    return 0;
}

/** @releases memory block */
void clean_marked_where_it_implements_the_release(void* block, int last)
{
    if (last)
    {
        free_block(block);
    }
    PASS_OWNERSHIP(block);
}

int clean_marked_after_acquiring_again(struct holder* holder)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    MEM_UNREF(&block);
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    holder->block = block;
    PASS_OWNERSHIP(block);
    return 0;
}
