/* Minimal /GS security-cookie support for our freestanding WDK link.
   We do not compile with /GS, so push/pop are no-ops; the check is honest. */
typedef unsigned long long u64;

u64 __security_cookie = 0x00002B992DDFA232ULL;

void __security_push_cookie(void)
{
}

void __security_pop_cookie(void)
{
}

void __security_check_cookie(u64 cookie)
{
    if (cookie != __security_cookie)
    {
        /* FAST_FAIL_STACK_COOKIE_CHECK_FAILURE */
        __asm__ __volatile__("mov w0, #2\n\t"
                             "brk #0");
    }
}
