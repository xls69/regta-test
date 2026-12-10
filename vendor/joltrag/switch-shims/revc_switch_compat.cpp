// posix_memalign for devkitA64, which declares it and does not ship it.
//
// The header has it once GNU extensions are on - that is why the compile stopped complaining
// - but the symbol is absent from the library, so the link fails with "undefined reference".
// A definition is what is needed, with C linkage to match the declaration; the static inline
// tried earlier could only ever collide with it.
//
// memalign is the same allocation with the older signature, and newlib does ship that, so
// this is the real thing rather than a stand-in: same memory, same alignment, released by
// the same free().
//
// Compiled into JoltRag only, and only for NINTENDO_SWITCH - see the CMakeLists.
#include <malloc.h>
#include <errno.h>
#include <stddef.h>

extern "C" int posix_memalign(void **out, size_t align, size_t size)
{
	// The POSIX contract: alignment must be a power of two and a multiple of sizeof(void*).
	if (align < sizeof(void *) || (align & (align - 1)) != 0)
		return EINVAL;
	void *p = memalign(align, size);
	if (p == NULL)
		return ENOMEM;
	*out = p;
	return 0;
}
