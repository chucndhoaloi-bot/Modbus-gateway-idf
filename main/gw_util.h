#ifndef GW_UTIL_H
#define GW_UTIL_H

#include <stdint.h>
#include <stddef.h>

void        gw_util_log_hex(const char *tag, const char *prefix,
                            const uint8_t *data, size_t len);
const char *gw_result_to_str(int result);
const char *gw_error_type_to_str(int error_type);

#endif /* GW_UTIL_H */
