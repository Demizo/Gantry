int clean_released_once_in_each_arm(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
#ifdef CONFIG_A
    MEM_UNREF(&block);
#else
    MEM_UNREF(&block);
#endif
    return 0;
}

int released_only_when_configured(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
#ifdef CONFIG_A
    MEM_UNREF(&block);
#endif
    return 0; // LEAK: block
}

int returns_early_when_configured(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
#ifdef CONFIG_A
    return 1; // LEAK: block
#endif
    MEM_UNREF(&block);
    return 0;
}

int released_in_some_arms_of_a_chain(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
#if defined(CONFIG_A)
    MEM_UNREF(&block);
#elif defined(CONFIG_B)
    MEM_UNREF(&block);
#elif defined(CONFIG_C)
    log_only();
#else
    MEM_UNREF(&block);
#endif
    return 0; // LEAK: block
}

int clean_released_in_every_arm_of_a_chain(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
#if defined(CONFIG_A)
    MEM_UNREF(&block);
#elif defined(CONFIG_B)
    MEM_UNREF(&block);
#else
    MEM_UNREF(&block);
#endif
    return 0;
}

int released_after_a_configured_release(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
#ifdef CONFIG_A
    MEM_UNREF(&block);
#else
    MEM_UNREF(&block);
#endif
    MEM_UNREF(&block); // RELEASED TWICE: block
    return 0;
}

int clean_with_a_disabled_early_return(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
#if 0
    if (debug())
    {
        return 1;
    }
#endif
    MEM_UNREF(&block);
    return 0;
}

int clean_released_in_the_enabled_arm(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
#if 1
    MEM_UNREF(&block);
#else
    keep(block);
#endif
    return 0;
}

int released_in_an_arm_after_a_disabled_one(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
#if 0
    MEM_UNREF(&block);
#elif defined(CONFIG_A)
    MEM_UNREF(&block);
#endif
    return 0; // LEAK: block
}

int declared_in_each_arm(struct net_buf_pool* pool)
{
#ifdef CONFIG_A
    struct net_buf* buf = net_buf_alloc(pool, K_NO_WAIT);
#else
    struct net_buf* buf = net_buf_alloc(pool, K_FOREVER);
#endif
    if (buf == NULL)
    {
        return -ENOMEM; // LEAK: buf
    }
    net_buf_unref(buf);
    return 0; // LEAK: buf
}
