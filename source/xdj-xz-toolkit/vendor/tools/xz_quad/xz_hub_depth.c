// SPDX-License-Identifier: GPL-2.0-only
#ifdef XZ_HOST_TEST
#include "mock_kernel.h"
#else
#include <linux/module.h>
#include <linux/usb.h>
#include <linux/usb/hcd.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/workqueue.h>
#endif
#include "port_layout.h"

static bool apply;
module_param(apply, bool, 0444);
MODULE_PARM_DESC(apply, "Change the qualified hub level; default is observation only");
static bool adopt_existing;
module_param(adopt_existing, bool, 0444);
MODULE_PARM_DESC(adopt_existing, "Also inspect an existing unbound childless loopback hub");
static unsigned int loopback_port;
module_param(loopback_port, uint, 0444);
MODULE_PARM_DESC(loopback_port, "Required top USB port (1 or 2) for a directly connected loopback cable");
static bool music_hubs;
module_param(music_hubs, bool, 0444);
MODULE_PARM_DESC(music_hubs, "Admit one idle high-speed USB hub on the opposite top port");
static bool shared_hub;
module_param(shared_hub, bool, 0444);
MODULE_PARM_DESC(shared_hub, "Admit one idle hub per top port and the loopback hub behind either; excludes loopback_port");
static unsigned int loopback_hub_devnum, music_hub_devnum, shared_hub_devnum;
module_param(loopback_hub_devnum, uint, 0444);
module_param(music_hub_devnum, uint, 0444);
module_param(shared_hub_devnum, uint, 0444);

/* Read-only, bounded admission trace. Values are reset only by module load.
 * These fields describe the last existing-device scan, not device addresses. */
static int scan_stage, reject_reason;
static int observed_level = -1, observed_state = -1;
static int observed_device_class = -1, observed_speed = -1;
static int observed_registered = -1, observed_interface_driver = -1;
static int observed_child_count = -1;
module_param(scan_stage, int, 0444);
module_param(reject_reason, int, 0444);
module_param(observed_level, int, 0444);
module_param(observed_state, int, 0444);
module_param(observed_device_class, int, 0444);
module_param(observed_speed, int, 0444);
module_param(observed_registered, int, 0444);
module_param(observed_interface_driver, int, 0444);
module_param(observed_child_count, int, 0444);

/* 1=no bus2, 2=HCD root unregistered, 3=no root, 4=no upstream,
 * 5=upstream mismatch, 6=no selected hub, 7=exiting/owned, 8=name/path,
 * 9=level, 10=speed, 11=VID/PID, 12=device class,
 * 13=parent topology, 14=unregistered, 15=state,
 * 16=configuration, 17=interface absent/bound/descriptor,
 * 18=children present, 19=qualified. */
static void diagnose_existing(struct usb_device *dev)
{
    const struct xz_quad_port *port = xz_quad_port(loopback_port);
    const struct usb_device *parent = dev->parent;
    const struct usb_interface *intf = dev->actconfig &&
        dev->actconfig->desc.bNumInterfaces == 1 ?
        dev->actconfig->interface[0] : NULL;
    unsigned int i;

    scan_stage = 5;
    observed_level = dev->level;
    observed_state = dev->state;
    observed_device_class = dev->descriptor.bDeviceClass;
    observed_speed = dev->speed;
    observed_registered = device_is_registered(&dev->dev);
    observed_interface_driver = intf ? !!intf->dev.driver : -1;
    observed_child_count = 0;
    for (i = 0; i < USB_MAXCHILDREN; ++i)
        observed_child_count += !!dev->children[i];

    if (!port || strcmp(dev_name(&dev->dev), port->usb) ||
        strcmp(dev->devpath, port->devpath)) reject_reason = 8;
    else if (dev->level != 2) reject_reason = 9;
    else if (dev->speed != USB_SPEED_HIGH) reject_reason = 10;
    else if (le16_to_cpu(dev->descriptor.idVendor) != 0x2b73 ||
             le16_to_cpu(dev->descriptor.idProduct) != 0x002e) reject_reason = 11;
    else if (dev->descriptor.bDeviceClass != USB_CLASS_HUB) reject_reason = 12;
    else if (!parent || parent->level != 1 || strcmp(parent->devpath, "1") ||
             le16_to_cpu(parent->descriptor.idVendor) != 0x0451 ||
             le16_to_cpu(parent->descriptor.idProduct) != 0x8027 ||
             !parent->parent || parent->parent->parent) reject_reason = 13;
    else if (!observed_registered) reject_reason = 14;
    else if (dev->state != USB_STATE_CONFIGURED &&
             dev->state != USB_STATE_SUSPENDED) reject_reason = 15;
    else if (!dev->actconfig || dev->descriptor.bNumConfigurations != 1 ||
             dev->actconfig->desc.bNumInterfaces != 1) reject_reason = 16;
    else if (!intf || intf->dev.driver || !intf->cur_altsetting ||
             intf->cur_altsetting->desc.bInterfaceNumber != 0 ||
             intf->cur_altsetting->desc.bInterfaceClass != USB_CLASS_HUB)
        reject_reason = 17;
    else if (observed_child_count) reject_reason = 18;
    else reject_reason = 19;
}

static DEFINE_MUTEX(target_lock);
static struct usb_device *target, *music_target, *shared_target;
static bool exiting;
static void cleanup_target(struct work_struct *work);
static void inspect_existing(void);
static DECLARE_DELAYED_WORK(cleanup_work, cleanup_target);

enum { SLOT_LOOPBACK, SLOT_MUSIC, SLOT_SHARED, SLOTS };

static struct usb_device **slot_owner(int slot)
{
    return slot == SLOT_SHARED ? &shared_target : slot == SLOT_MUSIC ? &music_target : &target;
}

static unsigned int *slot_devnum(int slot)
{
    return slot == SLOT_SHARED ? &shared_hub_devnum :
        slot == SLOT_MUSIC ? &music_hub_devnum : &loopback_hub_devnum;
}

static bool loopback_id(const struct usb_device *dev)
{
    return le16_to_cpu(dev->descriptor.idVendor) == 0x2b73 &&
        le16_to_cpu(dev->descriptor.idProduct) == 0x002e;
}

/* Caller holds target_lock. A child of a hub this module holds. */
static bool below_owned_hub(const struct usb_device *dev)
{
    return dev->parent && (dev->parent == music_target || dev->parent == shared_target);
}

/* Caller holds target_lock. Only a direct child of either physical top port
 * can be owned, and in shared_hub mode also the exact loopback hub one level
 * below a hub this module already holds. Any other hub below a top-port hub
 * still reaches the stock depth limit and is refused.
 *
 * shared_hub mode: music_target is the hub in top port 2, shared_target the
 * hub in top port 1. The loopback hub sits behind either, or directly in the
 * port that has no hub. */
static int hub_slot(const struct usb_device *dev)
{
    unsigned int top;
    if (shared_hub) {
        if (loopback_id(dev) && below_owned_hub(dev)) return SLOT_LOOPBACK;
        for (top = 1; top <= 2; ++top) {
            const struct xz_quad_port *port = xz_quad_port(top);
            if (!strcmp(dev_name(&dev->dev), port->usb) &&
                !strcmp(dev->devpath, port->devpath))
                return loopback_id(dev) ? SLOT_LOOPBACK : top == 1 ? SLOT_SHARED : SLOT_MUSIC;
        }
        return -1;
    }
    for (top = 0; top < (music_hubs ? 2u : 1u); ++top) {
        const struct xz_quad_port *port = xz_quad_port(top ? 3 - loopback_port : loopback_port);
        if (port && !strcmp(dev_name(&dev->dev), port->usb) &&
            !strcmp(dev->devpath, port->devpath)) return (int)top;
    }
    return -1;
}

static bool qualified_hub(const struct usb_device *dev, int slot)
{
    const struct usb_device *parent = dev->parent;
    unsigned int vendor = le16_to_cpu(dev->descriptor.idVendor);
    unsigned int product = le16_to_cpu(dev->descriptor.idProduct);
    bool loopback = loopback_id(dev);

    if (slot < 0 || dev->level != 2 || dev->speed != USB_SPEED_HIGH ||
        dev->devnum <= 0 || (slot == SLOT_LOOPBACK ? !loopback : (loopback || !vendor || !product)) ||
        dev->descriptor.bDeviceClass != USB_CLASS_HUB)
        return false;
    /* The holding hub passed the topology check below when it was admitted. */
    if (shared_hub && below_owned_hub(dev))
        return parent->level == 1;
    return parent && parent->level == 1 && !strcmp(parent->devpath, "1") &&
        le16_to_cpu(parent->descriptor.idVendor) == 0x0451 &&
        le16_to_cpu(parent->descriptor.idProduct) == 0x8027 &&
        parent->parent && !parent->parent->parent;
}

/* Caller holds the USB device lock. Interface binding also requires this
 * parent lock (drivers/base/bus.c driver_bind/driver_unbind). */
static bool idle_hub(struct usb_device *dev)
{
    struct usb_interface *intf;
    unsigned int i;

    /* A retained configuration can be autosuspended. usb_probe_interface()
     * autoresumes before calling the hub driver; this module does not resume. */
    if (!device_is_registered(&dev->dev) ||
        (dev->state != USB_STATE_CONFIGURED &&
         dev->state != USB_STATE_SUSPENDED) ||
        !dev->actconfig || dev->descriptor.bNumConfigurations != 1 ||
        dev->actconfig->desc.bNumInterfaces != 1)
        return false;
    intf = dev->actconfig->interface[0];
    if (!intf || intf->dev.driver || !intf->cur_altsetting ||
        intf->cur_altsetting->desc.bInterfaceNumber != 0 ||
        intf->cur_altsetting->desc.bInterfaceClass != USB_CLASS_HUB)
        return false;
    for (i = 0; i < USB_MAXCHILDREN; ++i)
        if (dev->children[i])
            return false;
    return true;
}

/* USB device lock -> target_lock; never acquire USB locks in the notifier.
 * No bind, reset, or configuration operations occur in this module. */
static void consider_locked(struct usb_device *dev, bool existing)
{
    struct usb_device **owned;
    int slot;

    mutex_lock(&target_lock);
    slot = hub_slot(dev);
    owned = slot_owner(slot);
    if (existing && !shared_hub && slot != SLOT_MUSIC) {
        if (exiting || target) reject_reason = 7;
        else diagnose_existing(dev);
    }
    if (!exiting && !*owned && qualified_hub(dev, slot) && idle_hub(dev)) {
        printk(KERN_INFO "xz_hub_depth: qualified %s existing=%u apply=%u slot=%d\n",
               dev_name(&dev->dev), existing, apply, slot);
        if (apply && try_module_get(THIS_MODULE)) {
            *owned = usb_get_dev(dev);
            *slot_devnum(slot) = dev->devnum;
            dev->level = 1;
            /* Generic-driver unbind can emit REMOVE while still configured. */
            schedule_delayed_work(&cleanup_work, HZ);
            printk(KERN_INFO "xz_hub_depth: level 2 -> 1; awaiting explicit hub bind\n");
        }
    }
    mutex_unlock(&target_lock);
}

static void cleanup_target(struct work_struct *work)
{
    unsigned int released = 0;
    int slot;
    (void)work;

    for (slot = 0; slot < SLOTS; ++slot) {
        struct usb_device **owned = slot_owner(slot);
        struct usb_device *dev;
        bool dropped = false;

        /* Never hold target_lock while acquiring a USB device lock. */
        mutex_lock(&target_lock);
        dev = usb_get_dev(*owned);
        mutex_unlock(&target_lock);
        if (!dev) continue;
        usb_lock_device(dev);
        mutex_lock(&target_lock);
        if (*owned == dev && dev->state == USB_STATE_NOTATTACHED) {
            dev->level = 2;
            *owned = NULL;
            *slot_devnum(slot) = 0;
            dropped = true;
            released++;
            printk(KERN_INFO "xz_hub_depth: physically disconnected; level restored\n");
        }
        mutex_unlock(&target_lock);
        usb_unlock_device(dev);
        if (dropped) usb_put_dev(dev); /* ownership reference */
        usb_put_dev(dev); /* temporary reference */
    }
    /* Recover replacement ADDs which arrived before deferred cleanup. The old
     * self-pins keep module text alive until any replacements acquire theirs. */
    if (released && adopt_existing) inspect_existing();
    mutex_lock(&target_lock);
    if (!exiting && (target || music_target || shared_target)) schedule_delayed_work(&cleanup_work, HZ);
    mutex_unlock(&target_lock);
    /* No module state access after the last ownership pin is released. An exit
     * that follows it still waits for this work in cancel_delayed_work_sync. */
    while (released--) module_put(THIS_MODULE);
}

static int hub_event(struct notifier_block *block, unsigned long action, void *data)
{
    struct usb_device *dev = data;
    (void)block;
    if (action == USB_DEVICE_ADD) {
        consider_locked(dev, false);
    } else if (action == USB_DEVICE_REMOVE) {
        mutex_lock(&target_lock);
        if (target == dev || music_target == dev || shared_target == dev) {
            printk(KERN_INFO "xz_hub_depth: REMOVE observed state=%u; cleanup deferred\n",
                   dev->state);
            schedule_delayed_work(&cleanup_work, HZ);
        }
        mutex_unlock(&target_lock);
    } else {
        return NOTIFY_DONE;
    }
    return NOTIFY_OK;
}

static struct notifier_block hub_notifier = { .notifier_call = hub_event };

/* Caller holds the USB device lock of a hub in a top port. A loopback hub that
 * enumerated below it while an earlier one was still owned is picked up here. */
static void inspect_below(struct usb_device *hub)
{
    unsigned int i;
    for (i = 0; i < USB_MAXCHILDREN; ++i) {
        struct usb_device *dev = hub->children[i];
        if (!dev || !loopback_id(dev)) continue;
        usb_lock_device(dev);
        consider_locked(dev, true);
        usb_unlock_device(dev);
    }
}

static void inspect_existing(void)
{
    struct usb_bus *bus;
    /* Match usbfs traversal locking. Only the two top-port children, and in
     * shared_hub mode a loopback hub below them, are inspected. A storage
     * device is never locked or changed. */
    scan_stage = 0;
    reject_reason = 1;
    mutex_lock(&usb_bus_list_lock);
    list_for_each_entry(bus, &usb_bus_list, bus_list) {
        struct usb_device *root, *upstream, *dev;
        if (bus->busnum != 2)
            continue;
        scan_stage = 1;
        if (!bus_to_hcd(bus)->rh_registered) { reject_reason = 2; continue; }
        if (!bus->root_hub) { reject_reason = 3; continue; }
        root = bus->root_hub;
        scan_stage = 2;
        usb_lock_device(root);
        upstream = root->children[0];
        if (upstream) {
            scan_stage = 3;
            usb_lock_device(upstream);
            if (upstream->level == 1 && !strcmp(upstream->devpath, "1") &&
                le16_to_cpu(upstream->descriptor.idVendor) == 0x0451 &&
                le16_to_cpu(upstream->descriptor.idProduct) == 0x8027) {
                unsigned int slot;
                for (slot = 0; slot < (music_hubs ? 2u : 1u); ++slot) {
                    const struct xz_quad_port *port = xz_quad_port(shared_hub ? slot + 1 :
                        slot ? 3 - loopback_port : loopback_port);
                    dev = upstream->children[port->child];
                    if (!dev) { if (!slot) reject_reason = 6; continue; }
                    /* Descriptor fields are stable under the parent lock.
                     * Bound hubs are inspected under their device lock but
                     * idle_hub refuses them without changing any metadata. */
                    if ((slot || shared_hub) && dev->descriptor.bDeviceClass != USB_CLASS_HUB) continue;
                    if (!slot) scan_stage = 4;
                    usb_lock_device(dev);
                    consider_locked(dev, true);
                    if (shared_hub && !loopback_id(dev)) inspect_below(dev);
                    usb_unlock_device(dev);
                }
            } else reject_reason = 5;
            usb_unlock_device(upstream);
        } else reject_reason = 4;
        usb_unlock_device(root);
    }
    mutex_unlock(&usb_bus_list_lock);
}

static int __init xz_hub_depth_init(void)
{
    if (shared_hub ? loopback_port || !music_hubs : !xz_quad_port(loopback_port))
        return -EINVAL;
#ifndef XZ_HOST_TEST
    BUILD_BUG_ON(offsetof(struct usb_device, dev) != 0x68);
    BUILD_BUG_ON(offsetof(struct usb_device, level) != 0x293);
    BUILD_BUG_ON(sizeof(struct module) != 320);
#endif
    usb_register_notify(&hub_notifier);
    if (adopt_existing)
        inspect_existing();
    /* No failure return after notifier registration, pin, or mutation. */
    printk(KERN_INFO "xz_hub_depth: registered apply=%u adopt_existing=%u loopback_port=%u music_hubs=%u shared_hub=%u\n",
           apply, adopt_existing, loopback_port, music_hubs, shared_hub);
    return 0;
}

static void __exit xz_hub_depth_exit(void)
{
    usb_unregister_notify(&hub_notifier);
    mutex_lock(&target_lock);
    exiting = true;
    mutex_unlock(&target_lock);
    cancel_delayed_work_sync(&cleanup_work);
    printk(KERN_INFO "xz_hub_depth: removed\n");
}

module_init(xz_hub_depth_init);
module_exit(xz_hub_depth_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Volatile XDJ-XZ loopback and opposite-port music hub metadata");
