int assigned_over_while_held(void* other)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    block = other; // ASSIGNED WHILE HELD: block
    MEM_UNREF(&block);
    return 0;
}

int assigned_over_on_a_path_that_holds(void* other, int flag)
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
    block = other; // ASSIGNED WHILE HELD: block
    MEM_UNREF(&block);
    return 0;
}

int clean_assigned_after_release(void* other)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    MEM_UNREF(&block);
    block = other;
    use(block);
    return 0;
}

int assigned_over_while_a_copy_holds_it(void)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    void* copy = block;
    block = NULL; // ASSIGNED WHILE HELD: block
    MEM_UNREF(&copy);
    return 0; // LEAK: block
}

/** @acquires memory out */
int clean_assigned_after_a_hand_off(void** out)
{
    void* block = NULL;
    if (MEM_ALLOC(4, &block))
    {
        return -1;
    }
    *out = block;
    block = NULL;
    return 0;
}

/** @releases memory block */
void assigned_over_a_parameter_promised_to_be_released(void* block, void* other)
{
    block = other; // ASSIGNED WHILE HELD: block
    MEM_UNREF(&block);
}

void walks_a_chain_referencing_each_link(struct link* first)
{
    struct link* current = first;
    while (current != NULL)
    {
        MEM_REF(current);
        current = current->next; // ASSIGNED WHILE HELD: current
    }
    PASS_OWNERSHIP(current);
}

void clean_walks_a_chain_handing_off_each_reference(struct link* first)
{
    struct link* current = first;
    while (current != NULL)
    {
        MEM_REF(current);
        PASS_OWNERSHIP(current);
        current = current->next;
    }
}
