int inner_declaration_released_instead_of_the_outer(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    {
        void* block = NULL;
        MEM_UNREF(&block);
    }
    return 0; // LEAK: block
}

int clean_inner_and_outer_released_on_their_own(struct net_buf_pool* pool)
{
    struct net_buf* buf = net_buf_alloc(pool, K_NO_WAIT);
    if (buf == NULL)
    {
        return -ENOMEM;
    }
    {
        struct net_buf* buf = net_buf_alloc(pool, K_NO_WAIT);
        if (buf != NULL)
        {
            net_buf_unref(buf);
        }
    }
    net_buf_unref(buf);
    return 0;
}

int outer_used_after_the_inner_was_released(struct net_buf_pool* pool)
{
    struct net_buf* buf = net_buf_alloc(pool, K_NO_WAIT);
    if (buf == NULL)
    {
        return -ENOMEM;
    }
    net_buf_unref(buf);
    for (struct net_buf* buf = take(); buf != NULL; buf = take())
    {
        net_buf_unref(buf);
    }
    use(buf); // USED AFTER RELEASE: buf
    return 0;
}

/** @releases net_buf buf */
void parameter_shadowed_by_a_local_release(struct net_buf* buf)
{
    {
        struct net_buf* buf = take();
        net_buf_unref(buf);
    }
} // LEAK: buf
