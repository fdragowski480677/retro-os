/* pci.h - the PCI bus: finding devices and reaching their registers.
 *
 * Every PCI device has 256 bytes of configuration space, reached through
 * ports 0xCF8 (which device and register) and 0xCFC (the data). The first
 * 64 bytes say what it is (vendor, device, class) and where its registers
 * are (the base address registers, BARs: I/O ports or memory). */
#ifndef PCI_H
#define PCI_H
#include <stdint.h>

struct pci_dev {
    uint8_t bus, dev, fn;
    uint16_t vendor, device;
    uint8_t class, subclass, progif;
};

/* the index-th device of a class (0 = the first); 1 if there is one */
int pci_find(uint8_t class, uint8_t subclass, int index, struct pci_dev *out);

uint32_t pci_read32(const struct pci_dev *d, uint8_t reg);
uint16_t pci_read16(const struct pci_dev *d, uint8_t reg);
void pci_write32(const struct pci_dev *d, uint8_t reg, uint32_t v);
void pci_write16(const struct pci_dev *d, uint8_t reg, uint16_t v);

/* BAR n: the I/O port (*io = 1) or memory address (*io = 0) it points at;
 * 0 if it is unused, or memory above 4 GiB, which we cannot reach */
uint32_t pci_bar(const struct pci_dev *d, int n, int *io);

/* switch on I/O and memory decoding, and DMA ("bus master") */
void pci_enable(const struct pci_dev *d);

#endif
