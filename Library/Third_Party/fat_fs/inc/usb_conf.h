/************************************************************
 * File     : usb_conf.h
 * Comment  : Compatibility shim for the original FatFs integer.h.
 *            The current project uses TF card diskio, not USB MSC.
************************************************************/

#ifndef __USB_CONF_H
#define __USB_CONF_H

/* Keep this file intentionally empty.  Some template FatFs releases
 * include usb_conf.h from integer.h only to get basic integer typedefs.
 * Our integer.h defines those types directly, but this shim also lets
 * older local copies compile if the include line is still present.
 */

#endif

/****************************End*****************************/
