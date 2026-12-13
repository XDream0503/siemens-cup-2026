/*-----------------------------------------------------------------------*/
/* Low level disk I/O module for TF card via SDIO                         */
/*-----------------------------------------------------------------------*/

#include "diskio.h"
#include "bsp_tfcard.h"

#define DEV_TF_CARD        0

static DSTATUS g_disk_status = STA_NOINIT;

bool assign_drives(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    return true;
}

DSTATUS disk_initialize(BYTE drv)
{
    if(DEV_TF_CARD != drv) {
        return STA_NOINIT;
    }

    if(0 == bsp_tfcard_init()) {
        g_disk_status = STA_NOINIT | STA_NODISK;
    } else {
        g_disk_status = 0;
    }

    return g_disk_status;
}

DSTATUS disk_status(BYTE drv)
{
    if(DEV_TF_CARD != drv) {
        return STA_NOINIT;
    }
    if(0 == bsp_tfcard_is_inserted()) {
        return STA_NOINIT | STA_NODISK;
    }
    return g_disk_status;
}

DRESULT disk_read(BYTE drv, BYTE *buff, DWORD sector, BYTE count)
{
    if((DEV_TF_CARD != drv) || (0 == buff) || (0 == count)) {
        return RES_PARERR;
    }
    if(0 != (disk_status(drv) & STA_NOINIT)) {
        return RES_NOTRDY;
    }

    return bsp_tfcard_read_blocks(buff, sector, count) ? RES_OK : RES_ERROR;
}

#if _READONLY == 0
DRESULT disk_write(BYTE drv, const BYTE *buff, DWORD sector, BYTE count)
{
    if((DEV_TF_CARD != drv) || (0 == buff) || (0 == count)) {
        return RES_PARERR;
    }
    if(0 != (disk_status(drv) & STA_NOINIT)) {
        return RES_NOTRDY;
    }

    return bsp_tfcard_write_blocks(buff, sector, count) ? RES_OK : RES_ERROR;
}
#endif

DRESULT disk_ioctl(BYTE drv, BYTE ctrl, void *buff)
{
    if(DEV_TF_CARD != drv) {
        return RES_PARERR;
    }
    if(0 != (disk_status(drv) & STA_NOINIT)) {
        return RES_NOTRDY;
    }

    switch(ctrl) {
    case CTRL_SYNC:
        return RES_OK;

    case GET_SECTOR_COUNT:
        if(0 == buff) {
            return RES_PARERR;
        }
        *(DWORD *)buff = bsp_tfcard_get_sector_count();
        return RES_OK;

    case GET_SECTOR_SIZE:
        if(0 == buff) {
            return RES_PARERR;
        }
        *(WORD *)buff = BSP_TFCARD_BLOCK_SIZE;
        return RES_OK;

    case GET_BLOCK_SIZE:
        if(0 == buff) {
            return RES_PARERR;
        }
        *(DWORD *)buff = 8;
        return RES_OK;

    default:
        return RES_PARERR;
    }
}
