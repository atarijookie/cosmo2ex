#ifndef _FSUTIL_H_
#define _FSUTIL_H_

#include <stdint.h>
#include "../common/helpers.h"
#include "out.h"

// everything happens in this folder of the tested drive (and its sub folders), the root stays as it was
#define FT_BASE         "\\FT"

extern int  drive;              // tested drive (0 = A:)
extern WORD tosVersion;
extern int  otherDrive;         // another existing drive (cross device Frename), -1 = none

// a DTA must be on an even address - TOS writes words / longs into it (CE_DD doesn't care, TOS does)
#define ALIGNED         __attribute__((aligned(4)))

// DTA offsets
#define DTA_ATTR        21
#define DTA_TIME        22
#define DTA_DATE        24
#define DTA_SIZE        26
#define DTA_NAME        30

void    fs_base(void);                              // tested drive, current path FT_BASE
void    fs_subdir(const char *name);                // FT_BASE\name: delete if exists, create, go in
void    fs_cleanup(const char *path);               // delete path (file or folder with all content), errors ignored
void    deleteRecursive(char *subPath);
BYTE    filenameExists(char *filename);
int32_t makeFile(const char *name, int32_t size);  // create a file with 'size' bytes ('A'..'Z'), returns 0 or error
int32_t fileSize(const char *name);                 // by Fsfirst, < 0 = error

// record helpers
void    rec_path(const char *key);                  // Dgetpath(cur drive) as an exact string
void    rec_dta(const char *prefix, const BYTE *dta, BYTE withDate);   // name, attr, size (+ date/time)

// Fsfirst / Fsnext through the whole result: count, attribs; names sorted + joined (and CRC) - all recorded
int     rec_search(const char *spec, WORD attr, BYTE listNames);

uint32_t crc32buf(uint32_t crc, const BYTE *data, int32_t len);
const char *driveRoot(int drv);                     // "X:\"

#endif
