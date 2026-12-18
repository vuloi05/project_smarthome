#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "home_manager.h"
#include "../common/net_utils.h"

static int g_tests_run = 0;
static int g_tests_failed = 0;

#define ASSERT_TRUE(cond) do { \
    g_tests_run++; \
    if (!(cond)) { \
        fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_tests_failed++; \
    } \
} while (0)

#define ASSERT_EQ_INT(expected, actual) do { \
    int _e = (expected), _a = (actual); \
    g_tests_run++; \
    if (_e != _a) { \
        fprintf(stderr, "  [FAIL] %s:%d: expected %d, got %d (%s)\n", \
                __FILE__, __LINE__, _e, _a, #actual); \
        g_tests_failed++; \
    } \
} while (0)

#define ASSERT_EQ_STR(expected, actual) do { \
    const char *_e = (expected), *_a = (actual); \
    g_tests_run++; \
    if (_a == NULL || strcmp(_e, _a) != 0) { \
        fprintf(stderr, "  [FAIL] %s:%d: expected \"%s\", got \"%s\" (%s)\n", \
                __FILE__, __LINE__, _e, _a ? _a : "(null)", #actual); \
        g_tests_failed++; \
    } \
} while (0)

static void test_home_init_and_reload(void) {
    printf("[*] Testing home_init(), home_save(), home_load()...\n");

    const char *db_path = "/tmp/test_home_manager_init.db";
    remove(db_path);

    UserAppData app;
    home_init(&app, db_path);

    /* Lan dau tao App ID, 1 nha mac dinh, 2 phong mac dinh */
    ASSERT_TRUE(strncmp(app.app_id, "APP_", 4) == 0);
    ASSERT_EQ_INT(12, (int)strlen(app.app_id));
    ASSERT_TRUE(house_find(&app, 1) != NULL);
    ASSERT_EQ_STR("Nha_Chinh", house_find(&app, 1)->name);
    ASSERT_TRUE(room_find(&app, 1) != NULL);
    ASSERT_EQ_STR("Phong_Khach", room_find(&app, 1)->name);
    ASSERT_TRUE(room_find(&app, 2) != NULL);
    ASSERT_EQ_STR("Phong_Ngu", room_find(&app, 2)->name);

    char saved_app_id[ID_LEN];
    strncpy(saved_app_id, app.app_id, sizeof(saved_app_id));

    /* Nap lai tu DB da ton tai: phai giu nguyen app_id */
    UserAppData reloaded;
    home_init(&reloaded, db_path);
    ASSERT_EQ_STR(saved_app_id, reloaded.app_id);
    ASSERT_TRUE(house_find(&reloaded, 1) != NULL);
    ASSERT_TRUE(room_find(&reloaded, 2) != NULL);

    /* Cac truong hop loi */
    ASSERT_EQ_INT(-1, home_save(&app, NULL));
    ASSERT_EQ_INT(-1, home_save(&app, "/tmp/nonexistent_dir_hm_999/test.db"));
    ASSERT_EQ_INT(-1, home_load(NULL, db_path));
    ASSERT_EQ_INT(-1, home_load(&app, NULL));
    ASSERT_EQ_INT(-1, home_load(&app, "/tmp/nonexistent_hm_file_999.db"));

    remove(db_path);
}

static void test_house_crud(void) {
    printf("[*] Testing House CRUD & validation...\n");

    UserAppData app;
    memset(&app, 0, sizeof(app));
    app.next_house_id = 1;
    app.next_room_id  = 1;

    /* Danh sach rong & NULL guards */
    house_list(&app);
    ASSERT_EQ_INT(-1, house_add(NULL, "Nha1"));
    ASSERT_EQ_INT(-1, house_add(&app, ""));
    ASSERT_EQ_INT(-1, house_add(&app, "Bad|House"));
    ASSERT_TRUE(house_find(NULL, 1) == NULL);
    ASSERT_TRUE(house_find(&app, 999) == NULL);
    ASSERT_EQ_INT(-1, house_rename(NULL, 1, "NhaMoi"));
    ASSERT_EQ_INT(-1, house_rename(&app, 1, ""));
    ASSERT_EQ_INT(-1, house_rename(&app, 1, "Bad|Name"));
    ASSERT_EQ_INT(-1, house_rename(&app, 999, "NhaMoi"));
    ASSERT_EQ_INT(-1, house_delete(NULL, 1));
    ASSERT_EQ_INT(-1, house_delete(&app, 999));

    /* Them, tim, doi ten */
    int h1 = house_add(&app, "Nha_So_1");
    int h2 = house_add(&app, "Nha_So_2");
    ASSERT_EQ_INT(1, h1);
    ASSERT_EQ_INT(2, h2);
    ASSERT_EQ_INT(0, house_rename(&app, h1, "Biet_Thu"));
    ASSERT_EQ_STR("Biet_Thu", house_find(&app, h1)->name);
    house_list(&app);

    /* Xoa nha phai xoa ca phong va thiet bi ben trong */
    int r1 = room_add(&app, h1, "Phong_Khach");
    ASSERT_TRUE(r1 > 0);
    ASSERT_EQ_INT(0, device_add_to_room(&app, r1, "L01", DEV_LIGHT, "Den_1", "127.0.0.1", 8001));
    ASSERT_EQ_INT(0, house_delete(&app, h1));
    ASSERT_TRUE(house_find(&app, h1) == NULL);
    ASSERT_TRUE(room_find(&app, r1) == NULL);
    ASSERT_TRUE(device_find(&app, "L01") == NULL);

    /* Kiem tra gioi han MAX_HOUSES */
    for (int i = 0; i < MAX_HOUSES - 1; i++) {
        char nm[32];
        snprintf(nm, sizeof(nm), "House_%d", i);
        ASSERT_TRUE(house_add(&app, nm) > 0);
    }
    ASSERT_EQ_INT(-1, house_add(&app, "Overflow_House"));
}

static void test_room_crud(void) {
    printf("[*] Testing Room CRUD & validation...\n");

    UserAppData app;
    memset(&app, 0, sizeof(app));
    app.next_house_id = 1;
    app.next_room_id  = 1;

    room_list_by_house(&app, 1);
    room_list_all(&app);

    int h1 = house_add(&app, "Nha_Chinh");
    ASSERT_TRUE(h1 > 0);

    /* Validation & NULL guards */
    ASSERT_EQ_INT(-1, room_add(NULL, h1, "Phong1"));
    ASSERT_EQ_INT(-1, room_add(&app, h1, ""));
    ASSERT_EQ_INT(-1, room_add(&app, h1, "Bad|Room"));
    ASSERT_EQ_INT(-1, room_add(&app, 9999, "Phong_Loi"));
    ASSERT_TRUE(room_find(NULL, 1) == NULL);
    ASSERT_TRUE(room_find(&app, 9999) == NULL);
    ASSERT_EQ_INT(-1, room_rename(NULL, 1, "Moi"));
    ASSERT_EQ_INT(-1, room_rename(&app, 1, ""));
    ASSERT_EQ_INT(-1, room_rename(&app, 1, "Bad|Room"));
    ASSERT_EQ_INT(-1, room_rename(&app, 9999, "Moi"));
    ASSERT_EQ_INT(-1, room_delete(NULL, 1));
    ASSERT_EQ_INT(-1, room_delete(&app, 9999));

    /* Them, doi ten, xoa cascade */
    int r1 = room_add(&app, h1, "Phong_A");
    int r2 = room_add(&app, h1, "Phong_B");
    ASSERT_TRUE(r1 > 0 && r2 > 0);
    ASSERT_EQ_INT(0, room_rename(&app, r1, "Phong_Lam_Viec"));
    ASSERT_EQ_STR("Phong_Lam_Viec", room_find(&app, r1)->name);

    room_list_by_house(&app, h1);
    room_list_all(&app);

    ASSERT_EQ_INT(0, device_add_to_room(&app, r1, "FAN01", DEV_FAN, "Quat_1", "127.0.0.1", 8002));
    ASSERT_EQ_INT(0, room_delete(&app, r1));
    ASSERT_TRUE(room_find(&app, r1) == NULL);
    ASSERT_TRUE(device_find(&app, "FAN01") == NULL);

    /* Day MAX_ROOMS */
    for (int i = 0; i < MAX_ROOMS - 1; i++) {
        char nm[32];
        snprintf(nm, sizeof(nm), "Room_%d", i);
        ASSERT_TRUE(room_add(&app, h1, nm) > 0);
    }
    ASSERT_EQ_INT(-1, room_add(&app, h1, "Overflow_Room"));
}

static void test_device_crud(void) {
    printf("[*] Testing Device CRUD & validation...\n");

    UserAppData app;
    memset(&app, 0, sizeof(app));
    app.next_house_id = 1;
    app.next_room_id  = 1;

    device_list_by_room(&app, 1);
    device_list_all(&app);

    int h1 = house_add(&app, "Nha_Test");
    int r1 = room_add(&app, h1, "Phong_1");
    int r2 = room_add(&app, h1, "Phong_2");

    ASSERT_TRUE(device_find(NULL, "D1") == NULL);
    ASSERT_TRUE(device_find(&app, NULL) == NULL);
    ASSERT_TRUE(device_find(&app, "MISSING") == NULL);

    /* Tham so khong hop le */
    ASSERT_EQ_INT(-1, device_add_to_room(NULL, r1, "D1", DEV_LIGHT, "Den", "127.0.0.1", 8001));
    ASSERT_EQ_INT(-1, device_add_to_room(&app, r1, "", DEV_LIGHT, "Den", "127.0.0.1", 8001));
    ASSERT_EQ_INT(-1, device_add_to_room(&app, r1, "D|1", DEV_LIGHT, "Den", "127.0.0.1", 8001));
    ASSERT_EQ_INT(-1, device_add_to_room(&app, r1, "D1", DEV_LIGHT, "Den|1", "127.0.0.1", 8001));
    ASSERT_EQ_INT(-1, device_add_to_room(&app, r1, "D1", DEV_LIGHT, "Den", "127|0.0.1", 8001));
    ASSERT_EQ_INT(-1, device_add_to_room(&app, r1, "D1", DEV_LIGHT, "Den", "127.0.0.1", 0));
    ASSERT_EQ_INT(-1, device_add_to_room(&app, r1, "D1", DEV_LIGHT, "Den", "127.0.0.1", -5));
    ASSERT_EQ_INT(-1, device_add_to_room(&app, r1, "D1", DEV_LIGHT, "Den", "127.0.0.1", 65536));
    ASSERT_EQ_INT(-1, device_add_to_room(&app, 9999, "D1", DEV_LIGHT, "Den", "127.0.0.1", 8001));

    /* Them thiet bi hop le & tim kiem khong phan biet hoa thuong */
    ASSERT_EQ_INT(0, device_add_to_room(&app, r1, "LIGHT01", DEV_LIGHT, "Den_Chinh", "192.168.1.10", 8001));
    ManagedDevice *d = device_find(&app, "light01");
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ_INT(r1, d->room_id);
    device_list_by_room(&app, r1);
    device_list_all(&app);

    /* Cap nhat thiet bi da ton tai sang phong moi va giu nguyen token */
    strncpy(d->token, "ABCDEF0123456789", TOKEN_LEN - 1);
    ASSERT_EQ_INT(0, device_add_to_room(&app, r2, "LIGHT01", DEV_AC, "Dieu_Hoa_Moi", "192.168.1.20", 8003));
    d = device_find(&app, "LIGHT01");
    ASSERT_TRUE(d != NULL);
    ASSERT_EQ_INT(r2, d->room_id);
    ASSERT_EQ_INT(DEV_AC, d->type);
    ASSERT_EQ_STR("Dieu_Hoa_Moi", d->name);
    ASSERT_EQ_STR("192.168.1.20", d->ip);
    ASSERT_EQ_INT(8003, d->tcp_port);
    ASSERT_EQ_STR("ABCDEF0123456789", d->token);

    device_list_by_room(&app, r2);
    device_list_all(&app);

    /* Doi ten va chuyen phong thiet bi */
    ASSERT_EQ_INT(-1, device_rename(NULL, "LIGHT01", "Ten_Moi"));
    ASSERT_EQ_INT(-1, device_rename(&app, "LIGHT01", NULL));
    ASSERT_EQ_INT(-1, device_rename(&app, "LIGHT01", "Ten|KhongHopLe"));
    ASSERT_EQ_INT(-1, device_rename(&app, "NOT_EXIST", "Ten_Moi"));
    ASSERT_EQ_INT(0, device_rename(&app, "LIGHT01", "Dieu_Hoa_Vip"));
    ASSERT_EQ_STR("Dieu_Hoa_Vip", device_find(&app, "LIGHT01")->name);

    ASSERT_EQ_INT(-1, device_move_room(NULL, "LIGHT01", r1));
    ASSERT_EQ_INT(-1, device_move_room(&app, "LIGHT01", 9999));
    ASSERT_EQ_INT(-1, device_move_room(&app, "NOT_EXIST", r1));
    ASSERT_EQ_INT(0, device_move_room(&app, "LIGHT01", r1));
    ASSERT_EQ_INT(r1, device_find(&app, "LIGHT01")->room_id);

    /* Xoa thiet bi */
    ASSERT_EQ_INT(-1, device_remove(NULL, "LIGHT01"));
    ASSERT_EQ_INT(-1, device_remove(&app, NULL));
    ASSERT_EQ_INT(-1, device_remove(&app, "NOT_EXIST"));
    ASSERT_EQ_INT(0, device_remove(&app, "LIGHT01"));
    ASSERT_TRUE(device_find(&app, "LIGHT01") == NULL);

    /* Day MAX_USER_DEVICES */
    for (int i = 0; i < MAX_USER_DEVICES; i++) {
        char did[24], nm[32];
        snprintf(did, sizeof(did), "DEV_%03d", i);
        snprintf(nm, sizeof(nm), "Thiet_Bi_%03d", i);
        ASSERT_EQ_INT(0, device_add_to_room(&app, r1, did, DEV_FAN, nm, "127.0.0.1", 8100 + i));
    }
    ASSERT_EQ_INT(-1, device_add_to_room(&app, r1, "DEV_OVERFLOW", DEV_LIGHT, "Extra", "127.0.0.1", 9000));
}

static void test_persistence_and_ghost_record_regression(void) {
    printf("[*] Testing persistence & ghost-record regression...\n");

    const char *db_path = "/tmp/test_home_manager_persist.db";
    remove(db_path);

    UserAppData app;
    memset(&app, 0, sizeof(app));
    app.next_house_id = 1;
    app.next_room_id  = 1;
    snprintf(app.app_id, sizeof(app.app_id), "APP_PERSIST");

    int h1 = house_add(&app, "Nha_A");
    int h2 = house_add(&app, "Nha_B");
    int r1 = room_add(&app, h1, "Phong_A1");
    ASSERT_TRUE(h1 > 0 && h2 > 0 && r1 > 0);

    ASSERT_EQ_INT(0, device_add_to_room(&app, r1, "DEV_NO_TOK", DEV_LIGHT, "Den_Khong_Tok", "10.0.0.1", 8001));
    ASSERT_EQ_INT(0, device_add_to_room(&app, r1, "DEV_TOK", DEV_AC, "Dieu_Hoa_Tok", "10.0.0.2", 8003));
    strncpy(device_find(&app, "DEV_TOK")->token, "TOK99887766", TOKEN_LEN - 1);
    ASSERT_EQ_INT(0, home_save(&app, db_path));

    /* Nap vao instance khac, xoa Nha_B roi luu lai */
    UserAppData other;
    memset(&other, 0, sizeof(other));
    ASSERT_EQ_INT(0, home_load(&other, db_path));
    ASSERT_TRUE(house_find(&other, h2) != NULL);
    ASSERT_EQ_INT(0, house_delete(&other, h2));
    ASSERT_EQ_INT(0, home_save(&other, db_path));

    /* Nap lai vao chinh struct app dang con Nha_B trong RAM -> Nha_B KHONG duoc hoi sinh */
    ASSERT_EQ_INT(0, home_load(&app, db_path));
    ASSERT_TRUE(house_find(&app, h1) != NULL);
    ASSERT_TRUE(house_find(&app, h2) == NULL);
    ASSERT_EQ_STR("", device_find(&app, "DEV_NO_TOK")->token);
    ASSERT_EQ_STR("TOK99887766", device_find(&app, "DEV_TOK")->token);

    /* Them dong trong va tag la vao file DB de kiem tra bo qua an toan */
    FILE *fp = fopen(db_path, "a");
    ASSERT_TRUE(fp != NULL);
    if (fp) {
        fprintf(fp, "\nUNKNOWN_TAG|foo|bar\nROOM|99|999|Orphan_Room\n");
        fclose(fp);
    }
    ASSERT_EQ_INT(0, home_load(&app, db_path));
    room_list_all(&app); /* In ca nhanh "Unknown" cho phong khong tim thay nha */

    remove(db_path);
}

int main(void) {
    printf("=== UNIT TEST: client_app/home_manager.c ===\n");

    test_home_init_and_reload();
    test_house_crud();
    test_room_crud();
    test_device_crud();
    test_persistence_and_ghost_record_regression();

    printf("\n=== KET QUA: %d assertions, %d failed ===\n",
           g_tests_run, g_tests_failed);
    return (g_tests_failed == 0) ? 0 : 1;
}
