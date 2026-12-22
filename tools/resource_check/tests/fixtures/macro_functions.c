ZTEST(suite, leak_in_a_function_defined_through_a_macro)
{
    void* buf = NULL;
    MEM_ALLOC(4, &buf);
    do_work(buf);
} // LEAK: buf

ZTEST(suite, clean_result_tested_in_a_function_defined_through_a_macro)
{
    void* buf = NULL;
    int ret = MEM_ALLOC(4, &buf);
    if (ret != 0)
    {
        return;
    }
    MEM_UNREF(buf);
}

#ifdef CONFIG_FEATURE
ZTEST(suite, leak_in_a_function_defined_through_a_macro_inside_an_ifdef)
{
    void* buf = NULL;
    MEM_ALLOC(4, &buf);
} // LEAK: buf
#endif

ZTEST(suite, clean_released_in_a_nested_block_inside_an_ifdef)
{
    void* buf = NULL;
    MEM_ALLOC(4, &buf);
#ifdef CONFIG_FEATURE
    {
        MEM_UNREF(buf);
    }
#else
    MEM_UNREF(buf);
#endif
}

int leak_in_a_function_after_one_defined_through_a_macro(void)
{
    void* buf = NULL;
    MEM_ALLOC(4, &buf);
    return 0; // LEAK: buf
}
