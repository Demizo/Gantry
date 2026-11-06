int released_in_a_loop_after_an_acquire_before_it(int count)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    for (int i = 0; i < count; i++)
    {
        MEM_UNREF(&block); // RELEASED TWICE: block
    }
    return 0; // LEAK: block
}

int used_in_a_loop_that_releases_it(struct net_buf* buf, int count)
{
    while (count-- > 0)
    {
        use(buf); // USED AFTER RELEASE: buf
        net_buf_unref(buf); // RELEASED TWICE: buf
    }
    return 0;
}

void released_in_a_do_while_loop(struct net_buf* buf, int more)
{
    do
    {
        net_buf_unref(buf); // RELEASED TWICE: buf
    } while (more);
}

int clean_released_and_reacquired_in_each_pass(struct net_buf_pool* pool, int count)
{
    struct net_buf* buf = net_buf_alloc(pool, K_NO_WAIT);
    if (buf == NULL)
    {
        return -ENOMEM;
    }
    for (int i = 0; i < count; i++)
    {
        net_buf_unref(buf);
        buf = net_buf_alloc(pool, K_NO_WAIT);
        if (buf == NULL)
        {
            return -ENOMEM;
        }
    }
    net_buf_unref(buf);
    return 0;
}

int clean_released_once_then_leaves_the_loop(struct net_buf* buf, int count)
{
    for (int i = 0; i < count; i++)
    {
        if (ready(i))
        {
            net_buf_unref(buf);
            break;
        }
    }
    return 0;
}

void clean_walks_a_chain_releasing_each_link(struct link* first)
{
    struct link* current = first;
    while (current != NULL)
    {
        struct link* next = current->next;
        MEM_UNREF(&current);
        current = next;
    }
}

void clean_drains_a_queue_into_one_local(void)
{
    event_t* event = NULL;
    while (k_msgq_get(&queue, (void*)&event, K_NO_WAIT) == 0)
    {
        EVENT_UNREF(&event);
    }
}

int clean_released_once_in_a_do_while_zero(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    do
    {
        use(block);
        MEM_UNREF(&block);
    } while (0);
    return 0;
}

int clean_released_once_in_a_do_while_false_that_may_break(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    do
    {
        if (skip())
        {
            break;
        }
        MEM_UNREF(&block);
        return 0;
    } while (false);
    MEM_UNREF(&block);
    return 1;
}

int clean_never_enters_a_while_zero(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    while (0)
    {
        MEM_UNREF(&block);
    }
    MEM_UNREF(&block);
    return 0;
}
