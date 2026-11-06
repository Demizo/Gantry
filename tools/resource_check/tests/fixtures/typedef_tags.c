/** @releases memory block_ptr */
typedef void (*release_fn)(void** block_ptr);

/** @releases net_buf frame on-success */
typedef int (*write_fn)(struct net_buf* frame, void* user_data);

int clean_released_through_a_typed_parameter(release_fn release)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    release(&block);
    return 0;
}

int clean_released_through_a_dereferenced_typed_parameter(release_fn release)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    (*release)(&block);
    return 0;
}

int released_twice_through_a_typed_local(const struct ops* ops)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    release_fn release = ops->release;
    release(&block);
    release(&block); // RELEASED TWICE: block
    return 0;
}

int clean_written_or_dropped(write_fn write, struct net_buf_pool* pool, void* user_data)
{
    struct net_buf* frame = net_buf_alloc(pool, K_NO_WAIT);
    if (frame == NULL)
    {
        return -ENOMEM;
    }
    if (write(frame, user_data) != SUCCESS)
    {
        net_buf_unref(frame);
        return -EIO;
    }
    return 0;
}

int kept_when_the_write_fails(write_fn write, struct net_buf_pool* pool, void* user_data)
{
    struct net_buf* frame = net_buf_alloc(pool, K_NO_WAIT);
    if (frame == NULL)
    {
        return -ENOMEM;
    }
    int ret = write(frame, user_data);
    if (ret != SUCCESS)
    {
        return ret; // LEAK: frame
    }
    return 0;
}

int untested_write(write_fn write, struct net_buf* frame, void* user_data)
{
    write(frame, user_data); // POLICY ERROR: write
    return 0;
}

int not_released_through_an_untagged_pointer(void (*release)(void**))
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    release(&block);
    return 0; // LEAK: block
}

int not_released_through_a_pointer_to_the_typedef(release_fn* release)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    (*release)(&block);
    return 0; // LEAK: block
}

/** @acquires memory return on-non-null */
typedef void* (*make_block_t)(void);

void result_of_a_typedef_call_dropped(make_block_t make)
{
    make(); // POLICY ERROR: make
}
