int clean_released_in_an_else_after_a_comment(int flag)
{
    void* buf;
    MEM_ALLOC(4, &buf);
    if (flag)
    {
        MEM_UNREF(buf);
    }
    else // not queued
    {
        MEM_UNREF(buf);
    }
    return 0;
}

int leak_in_an_else_after_comments(int flag)
{
    void* buf;
    MEM_ALLOC(4, &buf);
    if (flag)
    {
        do_work(buf);
    }
    else // not queued
    /* nothing to undo */
    {
        return 1; // LEAK: buf
    }
    MEM_UNREF(buf);
    return 0;
}
