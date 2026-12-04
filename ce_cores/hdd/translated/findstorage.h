#ifndef __FINDSTORAGE_H__
#define __FINDSTORAGE_H__

#include <stdint.h>

class TFindStorage {
public:
    TFindStorage();
    ~TFindStorage();

    int getSize(void);
    void clear(void);
    void copyDataFromOther(TFindStorage *other);

    void touch(void) { lastUse = ++useCounter; }  // mark as just used - the least recently used one is reused when all are taken

    uint32_t dta;
    uint32_t lastUse;           // useCounter value of the last Fsfirst / Fsnext on it

    static uint32_t useCounter;

    uint8_t *buffer;
    uint16_t count;             // count of items found

    uint16_t maxCount;          // maximum count of items that this buffer can hold
};

#endif
