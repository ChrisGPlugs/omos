// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Host stand-in for XODK's "input/usb/usb_host.h" (the libusbohci USB host), for test_memory_units.cpp: only the types,
// constants and calls XODK's memory-unit transport (src/console/memory_units/memory_units.cpp) uses. The calls are
// implemented by the test's fake host, which answers them from a simulated memory unit.
#pragma once

#include <cstdint>

#define USBH_OK 0
#define USBH_ERR_MEMORY_OUT (-10)
#define USBH_ERR_NOT_MATCHED (-20)
#define USBH_ERR_STALL (-30)
#define USBH_ERR_TRANSFER (-31)
#define EP_ADDR_DIR_IN 0x80
#define EP_ADDR_DIR_OUT 0x00
#define EP_ATTR_TT_BULK 0x02

struct EP_INFO_T {
    uint8_t bEndpointAddress;
    uint8_t bmAttributes;
};
struct DESC_IF_T {
    uint8_t bInterfaceClass;
    uint8_t bInterfaceProtocol;
    uint8_t bNumEndpoints;
};
struct ALT_IFACE_T {
    DESC_IF_T *ifd;
    EP_INFO_T *ep;
};
struct UDEV_T;
struct HC_DRV_T {
    int (*quit_xfer)(void *utr, EP_INFO_T *ep);
};
struct DESC_DEV_T {
    uint16_t idVendor;
    uint16_t idProduct;
};
struct UDEV_T {
    DESC_DEV_T descriptor;
    uint8_t port_num;
    HC_DRV_T *hc_driver;
};
struct IFACE_T {
    UDEV_T *udev;
    ALT_IFACE_T *aif;
    uint8_t if_num;
    void *context;
};
struct UTR_T {
    EP_INFO_T *ep;
    uint8_t *buff;
    uint32_t data_len;
    uint32_t xfer_len;
    void (*func)(UTR_T *);
    volatile int bIsTransferDone;
    int status;
};
struct UDEV_DRV_T {
    int (*probe)(IFACE_T *);
    void (*disconnect)(IFACE_T *);
    void *suspend;
    void *resume;
};

UTR_T *alloc_utr(UDEV_T *device);
void free_utr(UTR_T *transfer);
int usbh_bulk_xfer(UTR_T *transfer);
int usbh_quit_utr(UTR_T *transfer);
int usbh_ctrl_xfer(UDEV_T *device, uint8_t requestType, uint8_t request, uint16_t value, uint16_t index, uint16_t length, uint8_t *buffer,
                   uint32_t *transferred, uint32_t timeoutTicks);
int usbh_clear_halt(UDEV_T *device, uint16_t endpointAddress);
EP_INFO_T *usbh_iface_find_ep(IFACE_T *interface, uint8_t alternate, uint8_t directionAndType);
void *usbh_alloc_mem(int size);
void usbh_free_mem(void *memory, int size);
int usbh_register_driver(UDEV_DRV_T *driver);
