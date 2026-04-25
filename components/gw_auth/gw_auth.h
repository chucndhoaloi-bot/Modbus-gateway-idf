#ifndef GW_AUTH_H
#define GW_AUTH_H

#include "esp_http_server.h"
#include <stdbool.h>

/** HTTP Basic Auth check. Returns true if request is allowed to continue. */
bool gw_auth_check(httpd_req_t *req);

#endif /* GW_AUTH_H */
