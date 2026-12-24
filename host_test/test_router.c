/* Router: settings check, served subnet choice and boot mode. */
#include <stdio.h>
#include <string.h>
#include "router_core.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); s_failed++; } } while (0)
static int s_failed;

static void test_config(void)
{
    CHECK(!router_config_error(&(router_config_t){ 10, 0 }));
    CHECK(!router_config_error(&(router_config_t){ 0, 20 }));
    CHECK(!strcmp(router_config_error(&(router_config_t){ 0, 0 }), "Served and upstream must differ"));
    CHECK(!strcmp(router_config_error(&(router_config_t){ 7, 7 }), "Served and upstream must differ"));
    CHECK(!strcmp(router_config_error(&(router_config_t){ 4095, 0 }), "VLANs are 1 to 4094"));
}

static void test_subnet(void)
{
    CHECK(router_pick_subnet(ROUTER_IP(10,0,0,5), 0xffffff00) == 50);
    CHECK(router_pick_subnet(ROUTER_IP(192,168,50,7), 0xffffff00) == 60);
    CHECK(router_pick_subnet(ROUTER_IP(192,168,60,7), 0xffffff00) == 50);
    CHECK(router_pick_subnet(ROUTER_IP(192,168,1,7), 0xffffc000) == 0);    /* 192.168.0-63 covers both */
    CHECK(router_pick_subnet(ROUTER_IP(192,168,3,7), 0xffff0000) == 0);
}

static void test_boot(void)
{
    CHECK(router_boot_wanted(true, ROUTER_BOOT_MARKER));
    CHECK(!router_boot_wanted(false, ROUTER_BOOT_MARKER));   /* power cut or crash */
    CHECK(!router_boot_wanted(true, 0));
}

int main(void)
{
    test_config();
    test_subnet();
    test_boot();
    if (s_failed) {
        printf("%d failed\n", s_failed);
        return 1;
    }
    printf("router: all passed\n");
    return 0;
}
