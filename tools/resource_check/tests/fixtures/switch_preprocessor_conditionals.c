int leak_in_a_configured_case(int kind)
{
    void* buf;
    MEM_ALLOC(4, &buf);
    switch (kind)
    {
        case 1:
            break;
#ifdef CONFIG_A
        case 2:
            return 1; // LEAK: buf
#endif
        default:
            break;
    }
    MEM_UNREF(buf);
    return 0;
}

int clean_released_in_every_case(int kind)
{
    void* buf;
    MEM_ALLOC(4, &buf);
    switch (kind)
    {
        case 1:
            MEM_UNREF(buf);
            break;
#ifdef CONFIG_A
        case 2:
            MEM_UNREF(buf);
            break;
#else
        case 3:
            do_work(buf);
#endif
        default:
            MEM_UNREF(buf);
    }
    return 0;
}

int leak_by_falling_into_a_configured_case(int kind)
{
    void* buf;
    switch (kind)
    {
        case 1:
            MEM_ALLOC(4, &buf);
#ifdef CONFIG_A
        case 2:
            return 1; // LEAK: buf
#endif
        default:
            MEM_UNREF(buf);
    }
    return 0;
}

int leak_past_a_default_that_may_be_compiled_out(int kind)
{
    void* buf;
    MEM_ALLOC(4, &buf);
    switch (kind)
    {
        case 1:
            MEM_UNREF(buf);
            break;
#ifdef CONFIG_A
        default:
            MEM_UNREF(buf);
            break;
#endif
    }
    return 0; // LEAK: buf
}

int clean_released_after_a_conditional_in_a_case(int kind)
{
    void* buf;
    MEM_ALLOC(4, &buf);
    switch (kind)
    {
        default:
            MEM_UNREF(buf);
            break;
        case 1:
            do_work(buf);
#ifdef CONFIG_A
            do_other_work(buf);
#endif
            MEM_UNREF(buf);
            break;
    }
    return 0;
}
