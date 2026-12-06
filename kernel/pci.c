/* pci.c - PCI configuration space (see pci.h). */
#include "pci.h"
#include "io.h"

static uint32_t address(const struct pci_dev *d, uint8_t reg)
{
    return 0x80000000u | (uint32_t)d->bus << 16 | (uint32_t)d->dev << 11 |
           (uint32_t)d->fn << 8 | (reg & 0xFC);
}

uint32_t pci_read32(const struct pci_dev *d, uint8_t reg)
{
    uint32_t flags = irq_save();
    outl(0xCF8, address(d, reg));
    uint32_t v = inl(0xCFC);
    irq_restore(flags);
    return v;
}

uint16_t pci_read16(const struct pci_dev *d, uint8_t reg)
{
    return (uint16_t)(pci_read32(d, reg) >> ((reg & 2) * 8));
}

void pci_write32(const struct pci_dev *d, uint8_t reg, uint32_t v)
{
    uint32_t flags = irq_save();
    outl(0xCF8, address(d, reg));
    outl(0xCFC, v);
    irq_restore(flags);
}

void pci_write16(const struct pci_dev *d, uint8_t reg, uint16_t v)
{
    uint32_t flags = irq_save();
    outl(0xCF8, address(d, reg));
    outw((uint16_t)(0xCFC + (reg & 2)), v);
    irq_restore(flags);
}

int pci_find(uint8_t class, uint8_t subclass, int index, struct pci_dev *out)
{
    for (int bus = 0; bus < 256; bus++)
        for (int dev = 0; dev < 32; dev++)
            for (int fn = 0; fn < 8; fn++) {
                struct pci_dev d = { (uint8_t)bus, (uint8_t)dev, (uint8_t)fn, 0, 0, 0, 0, 0 };
                uint32_t id = pci_read32(&d, 0x00);
                if ((id & 0xFFFF) == 0xFFFF) {
                    if (fn == 0)
                        break;                  /* no device here at all */
                    continue;
                }
                uint32_t cls = pci_read32(&d, 0x08);
                d.vendor = (uint16_t)id;
                d.device = (uint16_t)(id >> 16);
                d.class = (uint8_t)(cls >> 24);
                d.subclass = (uint8_t)(cls >> 16);
                d.progif = (uint8_t)(cls >> 8);
                if (d.class == class && d.subclass == subclass && index-- == 0) {
                    *out = d;
                    return 1;
                }
                if (fn == 0 && !(pci_read32(&d, 0x0C) & 0x00800000))
                    break;                      /* not a multi-function device */
            }
    return 0;
}

uint32_t pci_bar(const struct pci_dev *d, int n, int *io)
{
    uint8_t reg = (uint8_t)(0x10 + 4 * n);
    uint32_t v = pci_read32(d, reg);
    if (v & 1) {
        *io = 1;
        return v & 0xFFFC;
    }
    *io = 0;
    if ((v & 6) == 4 && pci_read32(d, (uint8_t)(reg + 4)))
        return 0;                               /* 64-bit, above 4 GiB */
    return v & 0xFFFFFFF0u;
}

void pci_enable(const struct pci_dev *d)
{
    pci_write16(d, 0x04, (uint16_t)(pci_read16(d, 0x04) | 0x7));
}
