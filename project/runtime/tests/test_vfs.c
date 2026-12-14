#include "skyrecom/vfs.h"
#include <stdio.h>
#include <assert.h>
#include <string.h>

int main(void) {
    printf("=== TEST: SKYRECOM VFS (VIRTUAL FILE SYSTEM) ===\n");
    skyrecom_vfs_init(".");

    /* Path normalization test */
    char resolved[512];
    skyrecom_vfs_resolve_path("D:\\Skyrim\\Data\\Skyrim.esm", resolved, sizeof(resolved));
    printf("1. Path Normalization: 'D:\\Skyrim\\Data\\Skyrim.esm' -> '%s'\n", resolved);
    assert(strstr(resolved, "Data/Skyrim.esm") != NULL);

    /* EXP14 Regression: TESV.exe opens 'C:\SKYRECOM\AppData\Local\Skyrim\.\Plugins.txt' (with '\.\'!).
     * Canonicalization MUST collapse '/./' and '/../' segments so Android s_dir_cache never
     * rejects Plugins.txt (which broke all mod .esp/.bsa loading including SkyUI & MCM). */
    skyrecom_vfs_resolve_path("C:\\SKYRECOM\\AppData\\Local\\Skyrim\\.\\Plugins.txt", resolved, sizeof(resolved));
    assert(strstr(resolved, "/./") == NULL);
    assert(strstr(resolved, "AppData/Local/Skyrim/Plugins.txt") != NULL);

    skyrecom_vfs_resolve_path("Data\\Meshes\\..\\SkyUI.bsa", resolved, sizeof(resolved));
    assert(strstr(resolved, "/../") == NULL);
    assert(strstr(resolved, "Data/SkyUI.bsa") != NULL);

    skyrecom_vfs_resolve_path(".", resolved, sizeof(resolved));
    assert(strcmp(resolved, ".") == 0);
    printf("1b. Verified '/./' & '/../' canonicalization for TESV.exe Plugins.txt + BSA paths!\n");

    /* Test file creation, writing, seeking, reading */
    const char* test_file = "test_skyrecom_vfs_temp.bin";
    HANDLE hFile = skyrecom_create_file_a(test_file, GENERIC_WRITE | GENERIC_READ, 0, NULL, CREATE_ALWAYS, 0, 0);
    assert(hFile != INVALID_HANDLE_VALUE);
    printf("2. Created Test File via VFS Handle %u\n", (unsigned int)(uintptr_t)hFile);

    const char* sample_data = "Skyrim Legendary Edition AOT Recompilation VFS Data 1234567890";
    DWORD len = (DWORD)strlen(sample_data);
    DWORD written = 0;
    BOOL write_ok = skyrecom_write_file(hFile, sample_data, len, &written, NULL);
    assert(write_ok == TRUE);
    assert(written == len);
    printf("3. Wrote %u bytes to file\n", written);

    /* Test File Size */
    DWORD sz = skyrecom_get_file_size(hFile, NULL);
    assert(sz == len);
    printf("4. Verified File Size: %u bytes\n", sz);

    /* Seek back to beginning */
    DWORD pos = skyrecom_set_file_pointer(hFile, 0, NULL, FILE_BEGIN);
    assert(pos == 0);

    /* Read back and verify content */
    char read_buf[128] = {0};
    DWORD read_bytes = 0;
    BOOL read_ok = skyrecom_read_file(hFile, read_buf, len, &read_bytes, NULL);
    assert(read_ok == TRUE);
    assert(read_bytes == len);
    assert(strcmp(read_buf, sample_data) == 0);
    printf("5. Verified Read Content Match: '%s'\n", read_buf);

    skyrecom_close_handle(hFile);
    remove(test_file);

    /* Test Step-3 localized STRINGS fallback across GetFileAttributesA, GetFileAttributesExA,
     * FindFirstFileA, and CreateFileA (while preserving Step-1 Data/Strings miss for BSAs). */
    const char* eng_str_path = "Data\\Strings\\TestPlugin_English.STRINGS";
    HANDLE hEng = skyrecom_create_file_a(eng_str_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, 0);
    assert(hEng != INVALID_HANDLE_VALUE);
    const char* eng_payload = "TEST_ENG_STRINGS_PAYLOAD";
    DWORD eng_written = 0;
    assert(skyrecom_write_file(hEng, eng_payload, (DWORD)strlen(eng_payload), &eng_written, NULL) == TRUE);
    skyrecom_close_handle(hEng);

    /* Step-1 Data\Strings\TestPlugin_SPANISH.STRINGS must NOT trigger fallback so BSA Step-2 wins */
    assert(skyrecom_get_file_attributes_a("Data\\Strings\\TestPlugin_SPANISH.STRINGS") == INVALID_FILE_ATTRIBUTES);

    /* Step-3 STRINGS\TestPlugin_SPANISH.STRINGS MUST trigger fallback in ALL 4 Win32 file APIs */
    DWORD fb_attr = skyrecom_get_file_attributes_a("STRINGS\\TestPlugin_SPANISH.STRINGS");
    assert(fb_attr != INVALID_FILE_ATTRIBUTES && !(fb_attr & FILE_ATTRIBUTE_DIRECTORY));

    SKYRECOM_FILE_ATTR_DATA fb_ex;
    assert(skyrecom_get_file_attributes_ex_a("STRINGS\\TestPlugin_SPANISH.STRINGS", &fb_ex) == TRUE);
    assert(fb_ex.nFileSizeLow == (uint32_t)strlen(eng_payload));

    SKYRECOM_WIN32_FIND_DATAA fb_wfd;
    HANDLE hFind = skyrecom_find_first_file_a("STRINGS\\TestPlugin_SPANISH.STRINGS", &fb_wfd);
    assert(hFind != INVALID_HANDLE_VALUE);
    assert(fb_wfd.nFileSizeLow == (uint32_t)strlen(eng_payload));
    skyrecom_find_close(hFind);

    HANDLE hFb = skyrecom_create_file_a("STRINGS\\TestPlugin_SPANISH.STRINGS", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, 0);
    assert(hFb != INVALID_HANDLE_VALUE);
    char fb_buf[64] = {0};
    DWORD fb_read = 0;
    assert(skyrecom_read_file(hFb, fb_buf, (DWORD)sizeof(fb_buf) - 1, &fb_read, NULL) == TRUE);
    assert(fb_read == (DWORD)strlen(eng_payload));
    assert(strcmp(fb_buf, eng_payload) == 0);
    skyrecom_close_handle(hFb);
    skyrecom_delete_file_a(eng_str_path);

    /* Test Step-3 Scaleform Interface/Translate_<Lang>.txt fallback (prevents '$CONTINUE' UI tokens) */
    const char* eng_tr_path = "Data\\Interface\\Translate_ENGLISH.txt";
    HANDLE hTrEng = skyrecom_create_file_a(eng_tr_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, 0);
    assert(hTrEng != INVALID_HANDLE_VALUE);
    const char* tr_payload = "$CONTINUE\tCONTINUE\n";
    DWORD tr_written = 0;
    assert(skyrecom_write_file(hTrEng, tr_payload, (DWORD)strlen(tr_payload), &tr_written, NULL) == TRUE);
    skyrecom_close_handle(hTrEng);

    assert(skyrecom_get_file_attributes_a("Data\\Interface\\Translate_SPANISH.txt") == INVALID_FILE_ATTRIBUTES);
    SKYRECOM_FILE_ATTR_DATA tr_ex;
    assert(skyrecom_get_file_attributes_ex_a("Interface\\Translate_SPANISH.txt", &tr_ex) == TRUE);
    assert(tr_ex.nFileSizeLow == (uint32_t)strlen(tr_payload));
    HANDLE hTrFb = skyrecom_create_file_a("Interface\\Translate_SPANISH.txt", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, 0);
    assert(hTrFb != INVALID_HANDLE_VALUE);
    skyrecom_close_handle(hTrFb);
    skyrecom_delete_file_a(eng_tr_path);

    printf("6. Verified Step-3 Localized STRINGS + Interface/Translate Fallback across all 4 Win32 APIs!\n");

    /* 7. Button Icon Virtualization (PlayStation + optional Styled Xbox + Stock Xbox passthrough) */
    {
        char ps_swf[200], ps_dds[200], xb_dds[200];
        memset(ps_swf, 'P', sizeof(ps_swf)); memcpy(ps_swf, "FWS_PS_SWF", 10);
        memset(ps_dds, 'D', sizeof(ps_dds)); memcpy(ps_dds, "DDS_PS_A__", 10);
        memset(xb_dds, 'X', sizeof(xb_dds)); memcpy(xb_dds, "DDS_XBOX_A", 10);
        DWORD wr = 0;

        HANDLE h1 = skyrecom_create_file_a("SKYRECOM\\Recomp\\Cache\\btn_icons\\playstation\\skyui_buttonart.swf",
                                           GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, 0);
        assert(h1 != INVALID_HANDLE_VALUE);
        assert(skyrecom_write_file(h1, ps_swf, (DWORD)sizeof(ps_swf), &wr, NULL) == TRUE);
        skyrecom_close_handle(h1);

        HANDLE h2 = skyrecom_create_file_a("SKYRECOM\\Recomp\\Cache\\btn_icons\\playstation\\360_a.png.dds",
                                           GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, 0);
        assert(h2 != INVALID_HANDLE_VALUE);
        assert(skyrecom_write_file(h2, ps_dds, (DWORD)sizeof(ps_dds), &wr, NULL) == TRUE);
        skyrecom_close_handle(h2);

        HANDLE h3 = skyrecom_create_file_a("SKYRECOM\\Recomp\\Cache\\btn_icons\\xbox\\360_a.png.dds",
                                           GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, 0);
        assert(h3 != INVALID_HANDLE_VALUE);
        assert(skyrecom_write_file(h3, xb_dds, (DWORD)sizeof(xb_dds), &wr, NULL) == TRUE);
        skyrecom_close_handle(h3);

        HANDLE h4 = skyrecom_create_file_a("SKYRECOM\\Recomp\\Cache\\btn_icons\\playstation\\vanilla\\statsmenu.swf",
                                           GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, 0);
        assert(h4 != INVALID_HANDLE_VALUE);
        assert(skyrecom_write_file(h4, ps_swf, (DWORD)sizeof(ps_swf), &wr, NULL) == TRUE);
        skyrecom_close_handle(h4);

        /* Theme 0 = Stock Xbox (no override) */
        skyrecom_vfs_set_button_icon_theme(0);
        assert(skyrecom_get_file_attributes_a("Data\\Interface\\skyui\\buttonart.swf") == INVALID_FILE_ATTRIBUTES);
        assert(skyrecom_get_file_attributes_a("Data\\Interface\\statsmenu.swf") == INVALID_FILE_ATTRIBUTES);

        /* Theme 1 = PlayStation: virtual dirs + buttonart.swf + 360_a.png.dds + vanilla statsmenu.swf */
        skyrecom_vfs_set_button_icon_theme(1);
        assert(skyrecom_get_file_attributes_a("Data\\Interface\\skyui") == FILE_ATTRIBUTE_DIRECTORY);
        assert(skyrecom_get_file_attributes_a("Data\\Interface\\exported") == FILE_ATTRIBUTE_DIRECTORY);
        assert(skyrecom_get_file_attributes_a("Data\\Interface\\skyui\\buttonart.swf") == FILE_ATTRIBUTE_ARCHIVE);
        assert(skyrecom_get_file_attributes_a("Data\\Interface\\statsmenu.swf") == FILE_ATTRIBUTE_ARCHIVE);

        SKYRECOM_WIN32_FIND_DATAA bwfd;
        HANDLE hbf = skyrecom_find_first_file_a("Data\\Interface\\skyui\\buttonart.swf", &bwfd);
        assert(hbf != INVALID_HANDLE_VALUE);
        assert(strcmp(bwfd.cFileName, "buttonart.swf") == 0);
        skyrecom_find_close(hbf);

        HANDLE hRdPs = skyrecom_create_file_a("Data\\Interface\\exported\\360_a.png.dds",
                                              GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, 0);
        assert(hRdPs != INVALID_HANDLE_VALUE);
        char rbuf[32] = {0}; DWORD rd = 0;
        assert(skyrecom_read_file(hRdPs, rbuf, 10, &rd, NULL) == TRUE && rd == 10);
        assert(memcmp(rbuf, "DDS_PS_A__", 10) == 0);
        skyrecom_close_handle(hRdPs);

        HANDLE hRdStats = skyrecom_create_file_a("Data\\Interface\\statsmenu.swf",
                                                 GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, 0);
        assert(hRdStats != INVALID_HANDLE_VALUE);
        memset(rbuf, 0, sizeof(rbuf));
        assert(skyrecom_read_file(hRdStats, rbuf, 10, &rd, NULL) == TRUE && rd == 10);
        assert(memcmp(rbuf, "FWS_PS_SWF", 10) == 0);
        skyrecom_close_handle(hRdStats);

        /* Theme 3 = Optional Styled Xbox */
        skyrecom_vfs_set_button_icon_theme(3);
        HANDLE hRdXb = skyrecom_create_file_a("Data\\Interface\\exported\\360_a.png.dds",
                                              GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, 0);
        assert(hRdXb != INVALID_HANDLE_VALUE);
        memset(rbuf, 0, sizeof(rbuf));
        assert(skyrecom_read_file(hRdXb, rbuf, 10, &rd, NULL) == TRUE && rd == 10);
        assert(memcmp(rbuf, "DDS_XBOX_A", 10) == 0);
        skyrecom_close_handle(hRdXb);

        skyrecom_vfs_set_button_icon_theme(0);
        skyrecom_delete_file_a("SKYRECOM\\Recomp\\Cache\\btn_icons\\playstation\\skyui_buttonart.swf");
        skyrecom_delete_file_a("SKYRECOM\\Recomp\\Cache\\btn_icons\\playstation\\360_a.png.dds");
        skyrecom_delete_file_a("SKYRECOM\\Recomp\\Cache\\btn_icons\\playstation\\vanilla\\statsmenu.swf");
        skyrecom_delete_file_a("SKYRECOM\\Recomp\\Cache\\btn_icons\\xbox\\360_a.png.dds");
    }
    printf("7. Verified Button Icon Virtualization (PlayStation + optional Styled Xbox + Stock passthrough)!\n");

    /* 8. Verify PrivateProfile Section & SectionNames APIs (GreenTea / SKSE INI mods) */
    {
        const char* ini_rel = "Data\\SKSE\\Plugins\\test_section_api.ini";
        const char* ini_body =
            "\xEF\xBB\xBF; UTF-8 BOM + comment\r\n"
            "[Sec1]\r\n"
            "k1=v1\r\n"
            "k2 = v2 ; tail\r\n"
            "\r\n"
            "[Sec2]\r\n"
            "a=b\r\n";
        HANDLE hw = skyrecom_create_file_a(ini_rel, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, 0);
        assert(hw != INVALID_HANDLE_VALUE);
        DWORD written = 0;
        assert(skyrecom_write_file(hw, ini_body, (DWORD)strlen(ini_body), &written, NULL) == TRUE);
        skyrecom_close_handle(hw);

        char buf[64];
        memset(buf, 0xAA, sizeof(buf));
        DWORD n = skyrecom_get_private_profile_section_names_a(buf, sizeof(buf), ini_rel);
        assert(n == 10u);
        assert(memcmp(buf, "Sec1\0Sec2\0\0", 11) == 0);

        /* Exact-size buffer (11 bytes) must return nSize-2 = 9 matching real Windows kernel32 */
        memset(buf, 0xAA, sizeof(buf));
        n = skyrecom_get_private_profile_section_names_a(buf, 11u, ini_rel);
        assert(n == 9u && memcmp(buf, "Sec1\0Sec2\0\0", 11) == 0);

        /* Truncated buffer (10 bytes) must return nSize-2 = 8 */
        memset(buf, 0xAA, sizeof(buf));
        n = skyrecom_get_private_profile_section_names_a(buf, 10u, ini_rel);
        assert(n == 8u && memcmp(buf, "Sec1\0Sec\0\0", 10) == 0);

        /* GetPrivateProfileSectionA (case-insensitive section, trims around '=') */
        memset(buf, 0xAA, sizeof(buf));
        n = skyrecom_get_private_profile_section_a("sec1", buf, sizeof(buf), ini_rel);
        assert(n == 19u);
        assert(memcmp(buf, "k1=v1\0k2=v2 ; tail\0\0", 20) == 0);

        /* Truncated section buffer (20 bytes) returns nSize-2 = 18 */
        memset(buf, 0xAA, sizeof(buf));
        n = skyrecom_get_private_profile_section_a("Sec1", buf, 20u, ini_rel);
        assert(n == 18u && memcmp(buf, "k1=v1\0k2=v2 ; tail\0\0", 20) == 0);

        /* GetPrivateProfileStringA(NULL, ...) and (sec, NULL, ...) enumeration forms */
        memset(buf, 0xAA, sizeof(buf));
        n = skyrecom_get_private_profile_string_a(NULL, NULL, "", buf, sizeof(buf), ini_rel);
        assert(n == 10u && memcmp(buf, "Sec1\0Sec2\0\0", 11) == 0);

        memset(buf, 0xAA, sizeof(buf));
        n = skyrecom_get_private_profile_string_a("Sec1", NULL, "", buf, sizeof(buf), ini_rel);
        assert(n == 6u && memcmp(buf, "k1\0k2\0\0", 7) == 0);

        skyrecom_delete_file_a(ini_rel);
    }
    printf("8. Verified GetPrivateProfileSectionA / SectionNamesA / StringA enum semantics!\n");

    skyrecom_vfs_cleanup();
    printf("=== VFS TEST PASSED! ===\n");
    return 0;
}
