//--------------------------------------------------
// 01xx - Dsetdrv, Dgetdrv, Drvmap, Dfree, Dgetpath of other drives
//--------------------------------------------------
#include <mint/osbind.h>

#include "fsutil.h"

void test01(void)
{
    out_s("Dsetdrv, Dgetdrv, Dfree");

    WORD drives = Drvmap();
    int32_t res;
    int i;

    rec_test(0x0101, "Dsetdrv to tested drive");
    res = Dsetdrv(drive);
    rec_x("retIsDrvmap", res == drives);
    rec_x("dgetdrv", Dgetdrv() - drive);                // 0 = it's the tested drive

    //------------
    // another existing drive and back
    rec_test(0x0102, "Dsetdrv to other drive and back");
    if(otherDrive >= 0) {
        res = Dsetdrv(otherDrive);
        rec_x("retIsDrvmap", res == drives);
        rec_x("dgetdrvOther", Dgetdrv() == otherDrive);
        res = Dsetdrv(drive);
        rec_x("retIsDrvmap2", res == drives);
        rec_x("dgetdrvBack", Dgetdrv() == drive);
    }

    //------------
    // non-existing drive: TOS lets you set it
    int nonExisting = -1;
    for(i=15; i>=2; i--) {
        if(!(drives & (1 << i))) {
            nonExisting = i;
            break;
        }
    }

    rec_test(0x0103, "Dsetdrv to non-existing drive");
    if(nonExisting >= 0) {
        res = Dsetdrv(nonExisting);
        rec_x("retIsDrvmap", res == drives);
        rec_x("dgetdrvIsIt", Dgetdrv() == nonExisting);
    }
    Dsetdrv(drive);

    rec_test(0x0104, "Dsetdrv to drive 30 (out of range)");
    res = Dsetdrv(30);
    rec_x("retIsDrvmap", res == drives);
    rec_f("dgetdrv", Dgetdrv());                        // TOS dependent
    Dsetdrv(drive);
    rec_x("dgetdrvBack", Dgetdrv() == drive);

    //------------
    // per drive current path: set it on the tested drive, switch away, come back
    rec_test(0x0105, "Current path is kept per drive");
    Dsetpath(FT_BASE);
    if(otherDrive >= 0) {
        Dsetdrv(otherDrive);
        char path[128];
        res = Dgetpath(path, drive + 1);                // tested drive's path while another one is current
        rec_x("dgetpathRet", res);
        if(res == 0) rec_xs("dgetpathTested", path);
        Dsetdrv(drive);
    }
    rec_path("pathBack");

    rec_test(0x0106, "Dgetpath of non-existing drive");
    if(nonExisting >= 0) {
        char path[128];
        path[0] = 0;
        res = Dgetpath(path, nonExisting + 1);
        rec_f("ret", res);                              // TOS: 0 or EDRIVE - not compared, CE_DD doesn't own it
    }

    //------------
    // Dfree
    DWORD info[4];
    rec_test(0x0110, "Dfree on tested drive (0 = current)");
    memset(info, 0, sizeof(info));
    res = Dfree(info, 0);
    rec_x("ret", res);
    rec_f("freeClusters", info[0]);
    rec_f("totalClusters", info[1]);
    rec_f("bytesPerSector", info[2]);
    rec_f("sectorsPerCluster", info[3]);
    rec_x("freeLETotal", info[0] <= info[1]);
    rec_x("nonZero", info[1] != 0 && info[2] != 0 && info[3] != 0);

    rec_test(0x0111, "Dfree on tested drive by number");
    DWORD info2[4];
    memset(info2, 0, sizeof(info2));
    res = Dfree(info2, drive + 1);
    rec_x("ret", res);
    rec_x("sameTotal", info2[1] == info[1]);

    rec_test(0x0112, "Dfree - free space drops after 20 kB write");
    fs_base();
    DWORD bytesPerCluster = info[2] * info[3];
    res = makeFile("DFREE.TMP", 20000);
    rec_x("makeFile", res);
    memset(info2, 0, sizeof(info2));
    Dfree(info2, 0);
    DWORD usedBytes = (info[0] - info2[0]) * bytesPerCluster;
    rec_x("dropped", info2[0] < info[0]);
    rec_x("dropAtLeast20k", usedBytes >= 20000);
    rec_f("dropBytes", usedBytes);
    Fdelete("DFREE.TMP");

    rec_test(0x0113, "Dfree on non-existing drive");
    if(nonExisting >= 0) {
        res = Dfree(info2, nonExisting + 1);
        rec_f("ret", res);
    }

    fs_base();
}
