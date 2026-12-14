/* ============================================================================
 * SKYRECOM LE — Clean-Room Native Archive Extractor JNI Bridge
 *
 * Powered exclusively by permissive open-source libraries:
 *   - libarchive (BSD-2-Clause): ZIP, 7z, RAR4, RAR5 clean-room readers
 *   - liblzma / XZ Utils (0BSD): LZMA1/LZMA2/BCJ decompression
 *   - zlib (Zlib license, Android NDK system libz): Deflate decompression
 *
 * Security: Strictly sanitizes archive entry paths (blocks path traversal
 * '..', absolute paths, and symlink/device entries).
 * ============================================================================ */

#include <jni.h>
#include <android/log.h>
#include <archive.h>
#include <archive_entry.h>

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define ALOGI(...) __android_log_print(ANDROID_LOG_INFO,  "SKYRECOM_ARCHIVE", __VA_ARGS__)
#define ALOGE(...) __android_log_print(ANDROID_LOG_ERROR, "SKYRECOM_ARCHIVE", __VA_ARGS__)

static void normalize_entry_path(const char* raw, char* out, size_t cap) {
    if (!raw || !out || cap == 0) return;
    size_t w = 0;
    /* Skip leading slashes or "./" */
    while (*raw == '/' || *raw == '\\') raw++;
    while (raw[0] == '.' && (raw[1] == '/' || raw[1] == '\\')) raw += 2;
    for (; *raw && w + 1 < cap; ++raw) {
        char c = (*raw == '\\') ? '/' : *raw;
        if (c == '/' && w > 0 && out[w - 1] == '/') continue;
        out[w++] = c;
    }
    while (w > 0 && out[w - 1] == '/') w--;
    out[w] = '\0';
}

static int is_safe_rel_path(const char* p) {
    if (!p || !p[0]) return 0;
    if (p[0] == '/') return 0;
    const char* cur = p;
    while (*cur) {
        const char* slash = strchr(cur, '/');
        size_t len = slash ? (size_t)(slash - cur) : strlen(cur);
        if (len == 2 && cur[0] == '.' && cur[1] == '.') return 0;
        if (len == 1 && cur[0] == '.') return 0;
        if (!slash) break;
        cur = slash + 1;
    }
    return 1;
}

static int strcasecmp_ascii(const char* a, const char* b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++; b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int mkdirs_for_file(const char* full_path) {
    char tmp[1024];
    size_t len = strlen(full_path);
    if (len == 0 || len >= sizeof(tmp)) return -1;
    memcpy(tmp, full_path, len + 1);
    for (char* p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                /* ignore if parent already exists as dir */
            }
            *p = '/';
        }
    }
    return 0;
}

static struct archive* open_reader(const char* path) {
    struct archive* a = archive_read_new();
    if (!a) return NULL;
    archive_read_support_filter_all(a);
    archive_read_support_format_zip(a);
    archive_read_support_format_7zip(a);
    archive_read_support_format_rar(a);
    archive_read_support_format_rar5(a);
    archive_read_support_format_tar(a);
    if (archive_read_open_filename(a, path, 65536) != ARCHIVE_OK) {
        ALOGE("Failed to open archive '%s': %s", path, archive_error_string(a));
        archive_read_free(a);
        return NULL;
    }
    return a;
}

static int write_archive_data_to_file(struct archive* a, const char* dst_path) {
    if (mkdirs_for_file(dst_path) != 0) return -1;
    FILE* fp = fopen(dst_path, "wb");
    if (!fp) {
        ALOGE("fopen('%s') failed errno=%d", dst_path, errno);
        return -1;
    }
    const void* buff = NULL;
    size_t size = 0;
    la_int64_t offset = 0;
    int r;
    while ((r = archive_read_data_block(a, &buff, &size, &offset)) == ARCHIVE_OK) {
        if (size > 0 && fwrite(buff, 1, size, fp) != size) {
            fclose(fp);
            return -2;
        }
    }
    fclose(fp);
    if (r != ARCHIVE_EOF) {
        ALOGE("archive_read_data_block failed (%d): %s", r, archive_error_string(a));
        return -3;
    }
    return 0;
}

static int copy_file_binary(const char* src, const char* dst) {
    if (mkdirs_for_file(dst) != 0) return -1;
    FILE* in = fopen(src, "rb");
    if (!in) return -1;
    FILE* out = fopen(dst, "wb");
    if (!out) { fclose(in); return -1; }
    char buf[32768];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            fclose(in); fclose(out); return -2;
        }
    }
    fclose(in);
    fclose(out);
    return 0;
}

/* Native: String[] nativeListEntries(String archivePath)
 * Returns entries formatted as "normalized/path|sizeBytes|isDir(0/1)" */
JNIEXPORT jobjectArray JNICALL
Java_com_skyrecom_le_ArchiveExtractor_nativeListEntries(JNIEnv* env, jclass cls, jstring j_path) {
    (void)cls;
    if (!j_path) return NULL;
    const char* path = (*env)->GetStringUTFChars(env, j_path, NULL);
    struct archive* a = open_reader(path);
    (*env)->ReleaseStringUTFChars(env, j_path, path);
    if (!a) return NULL;

    size_t cap = 256, count = 0;
    char** items = (char**)malloc(cap * sizeof(char*));
    if (!items) { archive_read_free(a); return NULL; }

    struct archive_entry* entry = NULL;
    int r;
    while ((r = archive_read_next_header(a, &entry)) == ARCHIVE_OK) {
        const char* raw = archive_entry_pathname_utf8(entry);
        if (!raw) raw = archive_entry_pathname(entry);
        if (raw) {
            char norm[1024];
            normalize_entry_path(raw, norm, sizeof(norm));
            if (norm[0] && is_safe_rel_path(norm)) {
                mode_t ft = archive_entry_filetype(entry);
                int is_dir = (ft == AE_IFDIR) ? 1 : 0;
                int is_reg = (ft == AE_IFREG || ft == 0) ? 1 : 0;
                if (is_dir || is_reg) {
                    la_int64_t sz = archive_entry_size(entry);
                    if (sz < 0) sz = 0;
                    if (count >= cap) {
                        cap *= 2;
                        char** grown = (char**)realloc(items, cap * sizeof(char*));
                        if (!grown) break;
                        items = grown;
                    }
                    char line[1100];
                    snprintf(line, sizeof(line), "%s|%lld|%d", norm, (long long)sz, is_dir);
                    items[count++] = strdup(line);
                }
            }
        }
        archive_read_data_skip(a);
    }
    archive_read_free(a);

    jclass strCls = (*env)->FindClass(env, "java/lang/String");
    jobjectArray arr = (*env)->NewObjectArray(env, (jsize)count, strCls, NULL);
    for (size_t i = 0; i < count; ++i) {
        jstring s = (*env)->NewStringUTF(env, items[i]);
        (*env)->SetObjectArrayElement(env, arr, (jsize)i, s);
        (*env)->DeleteLocalRef(env, s);
        free(items[i]);
    }
    free(items);
    return arr;
}

/* Native: byte[] nativeReadEntryBytes(String archivePath, String entryPath, int maxBytes) */
JNIEXPORT jbyteArray JNICALL
Java_com_skyrecom_le_ArchiveExtractor_nativeReadEntryBytes(
        JNIEnv* env, jclass cls, jstring j_path, jstring j_entry, jint max_bytes) {
    (void)cls;
    if (!j_path || !j_entry) return NULL;
    const char* path = (*env)->GetStringUTFChars(env, j_path, NULL);
    const char* target_raw = (*env)->GetStringUTFChars(env, j_entry, NULL);
    char target[1024];
    normalize_entry_path(target_raw, target, sizeof(target));
    (*env)->ReleaseStringUTFChars(env, j_entry, target_raw);

    struct archive* a = open_reader(path);
    (*env)->ReleaseStringUTFChars(env, j_path, path);
    if (!a) return NULL;

    size_t limit = (max_bytes > 0) ? (size_t)max_bytes : (16u * 1024u * 1024u);
    jbyteArray result = NULL;
    struct archive_entry* entry = NULL;
    while (archive_read_next_header(a, &entry) == ARCHIVE_OK) {
        const char* raw = archive_entry_pathname_utf8(entry);
        if (!raw) raw = archive_entry_pathname(entry);
        char norm[1024] = {0};
        if (raw) normalize_entry_path(raw, norm, sizeof(norm));
        if (norm[0] && strcasecmp_ascii(norm, target) == 0) {
            size_t cap = 4096, len = 0;
            uint8_t* buf = (uint8_t*)malloc(cap);
            if (buf) {
                const void* block = NULL;
                size_t bsz = 0;
                la_int64_t off = 0;
                int r;
                while ((r = archive_read_data_block(a, &block, &bsz, &off)) == ARCHIVE_OK) {
                    if (len + bsz > limit) bsz = (limit > len) ? (limit - len) : 0;
                    if (bsz > 0) {
                        if (len + bsz > cap) {
                            while (cap < len + bsz) cap *= 2;
                            uint8_t* nb = (uint8_t*)realloc(buf, cap);
                            if (!nb) break;
                            buf = nb;
                        }
                        memcpy(buf + len, block, bsz);
                        len += bsz;
                    }
                    if (len >= limit) break;
                }
                result = (*env)->NewByteArray(env, (jsize)len);
                if (result && len > 0) {
                    (*env)->SetByteArrayRegion(env, result, 0, (jsize)len, (const jbyte*)buf);
                }
                free(buf);
            }
            break;
        }
        archive_read_data_skip(a);
    }
    archive_read_free(a);
    return result;
}

typedef struct {
    char* src_norm;
    char* dst_path;
} map_pair_t;

/* Native: int nativeExtractMapped(String archivePath, String[] srcPaths, String[] dstPaths, ProgressCallback cb)
 * Single sequential streaming pass (fast even on solid 7z/RAR5 archives!).
 * Returns count of extracted files, or < 0 on error. */
JNIEXPORT jint JNICALL
Java_com_skyrecom_le_ArchiveExtractor_nativeExtractMapped(
        JNIEnv* env, jclass cls, jstring j_path,
        jobjectArray j_srcs, jobjectArray j_dsts, jobject j_cb) {
    (void)cls;
    if (!j_path || !j_srcs || !j_dsts) return -1;
    jsize n = (*env)->GetArrayLength(env, j_srcs);
    if (n <= 0 || (*env)->GetArrayLength(env, j_dsts) != n) return 0;

    map_pair_t* pairs = (map_pair_t*)calloc((size_t)n, sizeof(map_pair_t));
    if (!pairs) return -2;
    for (jsize i = 0; i < n; ++i) {
        jstring js = (jstring)(*env)->GetObjectArrayElement(env, j_srcs, i);
        jstring jd = (jstring)(*env)->GetObjectArrayElement(env, j_dsts, i);
        const char* cs = (*env)->GetStringUTFChars(env, js, NULL);
        const char* cd = (*env)->GetStringUTFChars(env, jd, NULL);
        char norm[1024];
        normalize_entry_path(cs, norm, sizeof(norm));
        pairs[i].src_norm = strdup(norm);
        pairs[i].dst_path = strdup(cd);
        (*env)->ReleaseStringUTFChars(env, js, cs);
        (*env)->ReleaseStringUTFChars(env, jd, cd);
        (*env)->DeleteLocalRef(env, js);
        (*env)->DeleteLocalRef(env, jd);
    }

    jmethodID cb_mid = NULL;
    if (j_cb) {
        jclass cbCls = (*env)->GetObjectClass(env, j_cb);
        cb_mid = (*env)->GetMethodID(env, cbCls, "onProgress", "(IILjava/lang/String;)V");
        (*env)->DeleteLocalRef(env, cbCls);
    }

    const char* path = (*env)->GetStringUTFChars(env, j_path, NULL);
    struct archive* a = open_reader(path);
    (*env)->ReleaseStringUTFChars(env, j_path, path);
    if (!a) {
        for (jsize i = 0; i < n; ++i) { free(pairs[i].src_norm); free(pairs[i].dst_path); }
        free(pairs);
        return -3;
    }

    int extracted = 0;
    int err = 0;
    struct archive_entry* entry = NULL;
    while (archive_read_next_header(a, &entry) == ARCHIVE_OK) {
        mode_t ft = archive_entry_filetype(entry);
        if (ft != AE_IFREG && ft != 0) {
            archive_read_data_skip(a);
            continue;
        }
        const char* raw = archive_entry_pathname_utf8(entry);
        if (!raw) raw = archive_entry_pathname(entry);
        char norm[1024] = {0};
        if (raw) normalize_entry_path(raw, norm, sizeof(norm));

        const char* first_dst = NULL;
        for (jsize i = 0; i < n; ++i) {
            if (pairs[i].src_norm[0] && strcasecmp_ascii(norm, pairs[i].src_norm) == 0) {
                if (!first_dst) {
                    if (write_archive_data_to_file(a, pairs[i].dst_path) != 0) {
                        err = -4;
                        break;
                    }
                    first_dst = pairs[i].dst_path;
                    extracted++;
                } else {
                    if (copy_file_binary(first_dst, pairs[i].dst_path) != 0) {
                        err = -5;
                        break;
                    }
                    extracted++;
                }
                if (cb_mid && (extracted <= 5 || (extracted % 16) == 0 || extracted == n)) {
                    jstring jcur = (*env)->NewStringUTF(env, norm);
                    (*env)->CallVoidMethod(env, j_cb, cb_mid, (jint)extracted, (jint)n, jcur);
                    (*env)->DeleteLocalRef(env, jcur);
                }
            }
        }
        if (err != 0) break;
        if (!first_dst) {
            archive_read_data_skip(a);
        }
    }

    archive_read_free(a);
    for (jsize i = 0; i < n; ++i) { free(pairs[i].src_norm); free(pairs[i].dst_path); }
    free(pairs);
    return (err != 0) ? err : extracted;
}
