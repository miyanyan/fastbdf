// Exercise the default Windows SDK configuration in a separate translation unit.
#undef WIN32_LEAN_AND_MEAN
#undef NOMINMAX

#include <fastbdf/fastbdf.hpp>

#if defined(WIN32_LEAN_AND_MEAN) || defined(NOMINMAX)
#    error "fastbdf leaked Windows SDK configuration macros"
#endif

// The reverse include order is intentional. Winsock 1 would conflict here.
#include <winsock2.h>
