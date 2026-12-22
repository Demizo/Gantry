int leak_after_a_macro_block_that_returns(void* source, int flag)
{
    void* buf;
    CHECKIF(source == NULL)
    {
        return -EINVAL;
    }
    MEM_ALLOC(4, &buf);
    if (flag)
    {
        return 1; // LEAK: buf
    }
    MEM_UNREF(buf);
    return 0;
}

int leak_in_and_after_a_macro_block_that_returns(void* source)
{
    void* buf;
    MEM_ALLOC(4, &buf);
    CHECKIF(source == NULL)
    {
        return -EINVAL; // LEAK: buf
    }
    return 0; // LEAK: buf
}

int leak_after_a_macro_block_that_never_ends(void* source)
{
    void* buf;
    MEM_ALLOC(4, &buf);
    CHECKIF(source == NULL)
    {
        while (1)
        {
            wait_for_reset();
        }
    }
    return 0; // LEAK: buf
}

int clean_released_before_a_macro_block_returns(void* source)
{
    void* buf;
    MEM_ALLOC(4, &buf);
    CHECKIF(source == NULL)
    {
        MEM_UNREF(buf);
        return -EINVAL;
    }
    MEM_UNREF(buf);
    return 0;
}

int clean_released_in_a_macro_block(struct net_buf_pool* pool)
{
    struct net_buf* buf = net_buf_alloc(pool, K_NO_WAIT);
    if (buf == NULL)
    {
        return -ENOMEM;
    }
    K_SPINLOCK(&lock)
    {
        net_buf_unref(buf);
    }
    return 0;
}

int clean_released_in_a_macro_block_that_may_return(int flag)
{
    void* buf = NULL;
    int ret = MEM_ALLOC(4, &buf);
    K_SPINLOCK(&lock)
    {
        if (ret != 0)
        {
            return ret;
        }
        if (flag)
        {
            goto release;
        }
        do_work(buf);
    release:
        MEM_UNREF(buf);
    }
    return 0;
}
