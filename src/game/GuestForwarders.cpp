#include "xdk/hle.h"
// Existing code DLLs may import these former overrides from the host.
X86_EXTERN_FUNC(__imp__sub_00124CF0);

X86_FUNC(sub_00124CF0)
{
    __imp__sub_00124CF0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_001F3CC0);

X86_FUNC(sub_001F3CC0)
{
    __imp__sub_001F3CC0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_001F37E0);

X86_FUNC(sub_001F37E0)
{
    __imp__sub_001F37E0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_001F3140);

X86_FUNC(sub_001F3140)
{
    __imp__sub_001F3140(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_001FB560);

X86_FUNC(sub_001FB560)
{
    __imp__sub_001FB560(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_001FE1D0);

X86_FUNC(sub_001FE1D0)
{
    __imp__sub_001FE1D0(ctx, base);
}

// Older guest DLLs import this callback in addition to the native page tick.
__declspec(dllexport) void NameEntry(X86Context&, std::uint8_t*)
{
}
