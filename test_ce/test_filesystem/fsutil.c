#include <mint/osbind.h>

#include "fsutil.h"

void fs_base(void)
{
    Dsetdrv(drive);
    Dsetpath(FT_BASE);
}

void fs_subdir(const char *name)
{
    fs_base();
    fs_cleanup(name);
    (void) Dcreate(name);
    Dsetpath(name);
}

void fs_cleanup(const char *path)
{
    char dta[44] ALIGNED;
    memset(dta, 0, 44);
    Fsetdta((_DTA *) dta);

    if(Fsfirst(path, 0x17) != 0) {                  // doesn't exist
        return;
    }

    if(dta[DTA_ATTR] & 0x10) {
        (void) Fattrib(path, 1, 0x10);                     // the folder itself can't be RO, but just in case
        deleteRecursive((char *) path);
    } else {
        (void) Fattrib(path, 1, 0);                        // RO / hidden files can't be deleted
        Fdelete(path);
    }
}

void deleteRecursive(char *subPath)               // subPath: a name in the current folder or an absolute path
{
    if(strcmp(subPath, ".") == 0 || strcmp(subPath, "..") == 0) {
        return;
    }

    if(Dsetpath(subPath) != 0) {                    // can't go in? don't do anything else here
        return;
    }

    char dta[44] ALIGNED;
    memset(dta, 0, 44);
    Fsetdta((_DTA *) dta);
    int32_t res = Fsfirst("*.*", 0x17);

    while(res == 0) {
        if((dta[DTA_ATTR] & 0x10) != 0) {
            deleteRecursive(dta + DTA_NAME);
        } else {
            if(dta[DTA_ATTR] & 0x07) {
                (void) Fattrib(dta + DTA_NAME, 1, 0);
            }
            Fdelete(dta + DTA_NAME);
        }

        Fsetdta((_DTA *) dta);                      // the recursion changed it
        res = Fsnext();
    }

    // back up - no saved path: deep paths are long and this recursion runs on the small app stack. So subPath is
    // a name in the current folder, or an absolute path of a folder.
    Dsetpath("..");
    Ddelete(subPath);
}

BYTE filenameExists(char *filename)
{
    char dta[44] ALIGNED;
    memset(dta, 0, 44);
    Fsetdta((_DTA *) dta);

    // only the last part of the path is in the DTA
    char *last = filename, *p;
    for(p = filename; *p; p++) {
        if(*p == '\\' || *p == ':') {
            last = p + 1;
        }
    }

    int32_t res = Fsfirst(filename, 0x37);
    while(res == 0) {
        if(strcmpi(last, &dta[DTA_NAME]) == 0) {
            return 1;
        }
        res = Fsnext();
    }
    return 0;
}

int32_t makeFile(const char *name, int32_t size)
{
    char buf[64];
    int32_t f = Fcreate(name, 0);
    if(f < 0) {
        return f;
    }

    int i;
    for(i=0; i<64; i++) {
        buf[i] = 'A' + (i % 26);
    }

    while(size > 0) {
        int32_t n = (size > 64) ? 64 : size;
        int32_t w = Fwrite((int16_t) f, n, buf);
        if(w != n) {
            Fclose((int16_t) f);
            return (w < 0) ? w : -1;
        }
        size -= n;
    }

    Fclose((int16_t) f);
    return 0;
}

int32_t fileSize(const char *name)
{
    BYTE dta[44] ALIGNED;
    memset(dta, 0, 44);
    Fsetdta((_DTA *) dta);
    int32_t res = Fsfirst(name, 0x17);
    if(res != 0) {
        return res;
    }
    return (int32_t) ((((DWORD) dta[26]) << 24) | (((DWORD) dta[27]) << 16) | (((DWORD) dta[28]) << 8) | dta[29]);
}

void rec_path(const char *key)
{
    static char path[1024];                         // GEMDOS doesn't know the buffer size - deep CE paths are long
    memset(path, 0, sizeof(path));
    int32_t res = Dgetpath(path, 0);
    if(res != 0) {
        rec_x(key, res);
    } else {
        rec_xs(key, path);
        int len = strlen(path);
        if(len > 80) {                              // the string is cut in the log - length + CRC of all of it
            char k[32];
            ce_snprintf(k, sizeof(k), "%sLen", key);
            rec_x(k, len);
            ce_snprintf(k, sizeof(k), "%sCrc", key);
            rec_xh(k, crc32buf(0, (const BYTE *) path, len));
        }
    }
}

void rec_dta(const char *prefix, const BYTE *dta, BYTE withDate)
{
    char key[24];
    DWORD size = (((DWORD) dta[26]) << 24) | (((DWORD) dta[27]) << 16) | (((DWORD) dta[28]) << 8) | dta[29];

    ce_snprintf(key, sizeof(key), "%sname", prefix);
    rec_xs(key, (const char *) dta + DTA_NAME);
    ce_snprintf(key, sizeof(key), "%sattr", prefix);
    rec_xh(key, dta[DTA_ATTR]);
    ce_snprintf(key, sizeof(key), "%ssize", prefix);
    rec_x(key, (int32_t) size);

    if(withDate) {
        ce_snprintf(key, sizeof(key), "%stime", prefix);
        rec_xh(key, (dta[DTA_TIME] << 8) | dta[DTA_TIME + 1]);
        ce_snprintf(key, sizeof(key), "%sdate", prefix);
        rec_xh(key, (dta[DTA_DATE] << 8) | dta[DTA_DATE + 1]);
    }
}

//--------------------------------------------------
#define MAX_NAMES   400
static char names[MAX_NAMES][13];
static BYTE attrs[MAX_NAMES];

static int nameCmp(const char *a, const char *b)   // libacsiscsi's strcmp() only says equal / not equal, no order
{
    while(*a && *a == *b) {
        a++;
        b++;
    }
    return (int) (unsigned char) *a - (int) (unsigned char) *b;
}

static void sortNames(int cnt)          // insertion sort, names + attribs
{
    int i, j;
    char tmp[13];
    BYTE ta;

    for(i=1; i<cnt; i++) {
        memcpy(tmp, names[i], 13);
        ta = attrs[i];
        j = i - 1;
        while(j >= 0 && nameCmp(names[j], tmp) > 0) {
            memcpy(names[j + 1], names[j], 13);
            attrs[j + 1] = attrs[j];
            j--;
        }
        memcpy(names[j + 1], tmp, 13);
        attrs[j + 1] = ta;
    }
}

int rec_search(const char *spec, WORD attr, BYTE listNames)
{
    BYTE dta[44] ALIGNED;
    int cnt = 0, dirs = 0;

    memset(dta, 0, 44);
    Fsetdta((_DTA *) dta);
    int32_t res = Fsfirst(spec, attr);
    rec_x("first", res);

    int32_t last = res;
    while(res == 0) {
        if(cnt < MAX_NAMES) {
            memcpy(names[cnt], dta + DTA_NAME, 13);
            names[cnt][12] = 0;
            attrs[cnt] = dta[DTA_ATTR];
        }
        if(dta[DTA_ATTR] & 0x10) {
            dirs++;
        }
        cnt++;
        res = Fsnext();
        last = res;
        if(cnt > 2000) {                    // endless loop protection
            break;
        }
    }

    rec_x("count", cnt);
    rec_x("dirs", dirs);
    if(cnt) {
        rec_x("end", last);                 // Fsnext at the end - ENMFIL
    }

    int n = (cnt < MAX_NAMES) ? cnt : MAX_NAMES;
    sortNames(n);

    uint32_t crc = 0;
    int i;
    for(i=0; i<n; i++) {
        crc = crc32buf(crc, (const BYTE *) names[i], strlen(names[i]));
        crc = crc32buf(crc, &attrs[i], 1);
    }
    rec_xh("crc", crc);

    if(listNames) {                         // names with attribs, sorted: "NAME/10 FILE/20 ..." - in lines of ~70 chars
        char line[80], key[12];
        int len = 0, part = 1;
        line[0] = 0;
        for(i=0; i<n; i++) {
            char item[20];
            ce_snprintf(item, sizeof(item), "%s/%02x ", names[i], attrs[i]);
            if(len + strlen(item) > 70) {
                ce_snprintf(key, sizeof(key), "names%d", part++);
                rec_xs(key, line);
                len = 0;
                line[0] = 0;
            }
            strcpy(line + len, item);
            len += strlen(item);
        }
        if(len) {
            ce_snprintf(key, sizeof(key), "names%d", part);
            rec_xs(key, line);
        }
    }
    return cnt;
}

uint32_t crc32buf(uint32_t crc, const BYTE *data, int32_t len)
{
    crc = ~crc;
    while(len-- > 0) {
        crc ^= *data++;
        int k;
        for(k=0; k<8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320 & (-(crc & 1)));
        }
    }
    return ~crc;
}

const char *driveRoot(int drv)
{
    static char root[4];
    root[0] = 'A' + drv;
    root[1] = ':';
    root[2] = '\\';
    root[3] = 0;
    return root;
}
