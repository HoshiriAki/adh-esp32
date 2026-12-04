#include "fake_sdk.h"
bool test_lwip_link_up(const struct netif *);
#define netif_is_link_up(impl) test_lwip_link_up(impl)
