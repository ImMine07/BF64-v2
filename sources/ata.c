#include "bf64.h"

/* =========================================================================
 * BF64 v2.0 Bare-Metal Storage Driver: ATA PIO (IDE) + AHCI (SATA)
 *   1) Legacy Primary/Secondary IDE (0x1F0/0x3F6, 0x170/0x376) + PCI IDE
 *      - Strict BSY-first polling, Alternate Status 400ns delays
 *      - Single-sector PIO with automatic SRST reset + retry
 *      - LBA28 / LBA48(clamped) / legacy CHS fallback
 *   2) PCI AHCI 1.0+ SATA Controller (Class 0x01, Subclass 0x06, BAR5 MMIO)
 *      - Direct 32-bit flat MMIO & DMA (VirtualBox ICH8M/ICH9, QEMU Q35, PC)
 *      - 1024B/256B/128B/512B hardware-aligned static DMA buffers in .bss
 *      - IDENTIFY (0xEC), READ/WRITE DMA EXT (0x25/0x35) & DMA28 (0xC8/0xCA)
 * ========================================================================= */

#define ATA_REG_DATA    0
#define ATA_REG_ERR     1
#define ATA_REG_SECCNT  2
#define ATA_REG_LBA0    3
#define ATA_REG_LBA1    4
#define ATA_REG_LBA2    5
#define ATA_REG_DRV     6
#define ATA_REG_STAT    7
#define ATA_REG_CMD     7

#define ATA_SR_ERR      0x01
#define ATA_SR_DRQ      0x08
#define ATA_SR_DF       0x20
#define ATA_SR_DRDY     0x40
#define ATA_SR_BSY      0x80

#define ATA_CMD_READ      0x20
#define ATA_CMD_WRITE     0x30
#define ATA_CMD_READ_DMA  0xC8
#define ATA_CMD_WRITE_DMA 0xCA
#define ATA_CMD_READ_EXT  0x25
#define ATA_CMD_WRITE_EXT 0x35
#define ATA_CMD_FLUSH     0xE7
#define ATA_CMD_ID        0xEC

#define ATA_CTRL_NIEN   0x02
#define ATA_CTRL_SRST   0x04

#define ATA_POLL_LIMIT  500000U
#define MAX_ATA_CHANS   8
#define MAX_ATA_DEVS    24

/* AHCI HBA & Port register indices (32-bit DWORD offsets) */
#define HBA_GHC         (0x04 / 4)
#define HBA_PI          (0x0C / 4)

#define PX_CLB          (0x00 / 4)
#define PX_CLBU         (0x04 / 4)
#define PX_FB           (0x08 / 4)
#define PX_FBU          (0x0C / 4)
#define PX_IS           (0x10 / 4)
#define PX_IE           (0x14 / 4)
#define PX_CMD          (0x18 / 4)
#define PX_TFD          (0x20 / 4)
#define PX_SIG          (0x24 / 4)
#define PX_SSTS         (0x28 / 4)
#define PX_SERR         (0x30 / 4)
#define PX_CI           (0x38 / 4)

#define PX_CMD_ST       0x0001U
#define PX_CMD_SUD      0x0002U
#define PX_CMD_POD      0x0004U
#define PX_CMD_FRE      0x0010U
#define PX_CMD_FR       0x4000U
#define PX_CMD_CR       0x8000U

#define SATA_SIG_ATA    0x00000101U
#define SATA_SIG_ATAPI  0xEB140101U
#define SATA_SIG_SEMB   0xC33C0101U
#define SATA_SIG_PM     0x96690101U

#define DEV_KIND_NONE   0
#define DEV_KIND_PIO    1
#define DEV_KIND_AHCI   2

typedef struct {
    uint16_t io;
    uint16_t ctrl;
} AtaChan;

typedef struct {
    uint8_t  kind;        /* DEV_KIND_NONE / PIO / AHCI */
    uint8_t  slave;       /* PIO: 0=Master, 1=Slave | AHCI: port index */
    uint16_t io;          /* PIO: I/O base */
    uint16_t ctrl;        /* PIO: AltStatus/Ctrl port */
    bool     use_lba;     /* PIO: LBA28 vs CHS | AHCI: LBA48 vs DMA28 */
    bool     has_flush;
    uint16_t chs_heads;
    uint16_t chs_spt;
    uint32_t ahci_port_mmio; /* AHCI: physical MMIO base of port regs */
    uint32_t sectors;
} AtaDev;

static AtaDev   s_devs[MAX_ATA_DEVS];
static bool     s_inited = false;
static uint32_t s_ahci_active_mmio = 0;

/* Strictly hardware-aligned shared DMA buffers for AHCI (up to 32 sectors/cmd) */
#define AHCI_DMA_MAX_SECS 32U
static uint8_t s_ahci_clb[1024]                    __attribute__((aligned(1024)));
static uint8_t s_ahci_fb[256]                      __attribute__((aligned(256)));
static uint8_t s_ahci_ctbl[256]                    __attribute__((aligned(128)));
static uint8_t s_ahci_dma[AHCI_DMA_MAX_SECS * 512] __attribute__((aligned(4096)));

static inline void mb(void) { __asm__ volatile("" ::: "memory"); }

static inline void insw_rep(uint16_t port, void *dst, uint32_t words) {
    __asm__ volatile("cld; rep insw" : "+D"(dst), "+c"(words) : "d"(port) : "memory");
}

static inline void outsw_rep(uint16_t port, const void *src, uint32_t words) {
    __asm__ volatile("cld; rep outsw" : "+S"(src), "+c"(words) : "d"(port) : "memory");
}

/* --- PCI Configuration Space (Type 1) --- */

static uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t reg) {
    uint32_t addr = 0x80000000U |
                    ((uint32_t)bus << 16) |
                    ((uint32_t)dev << 11) |
                    ((uint32_t)fn  << 8)  |
                    ((uint32_t)reg & 0xFCU);
    outl(0xCF8, addr);
    return inl(0xCFC);
}

static void pci_write32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t reg, uint32_t val) {
    uint32_t addr = 0x80000000U |
                    ((uint32_t)bus << 16) |
                    ((uint32_t)dev << 11) |
                    ((uint32_t)fn  << 8)  |
                    ((uint32_t)reg & 0xFCU);
    outl(0xCF8, addr);
    outl(0xCFC, val);
}

/* --- Common IDENTIFY Capacity Parser --- */

static bool parse_identify_words(const uint16_t id[256], uint32_t *out_secs,
                                 bool *out_lba48, bool *out_lba28, bool *out_flush,
                                 uint16_t *out_heads, uint16_t *out_spt) {
    /* Bit 15 of word 0 must be 0 for ATA disks (1 = ATAPI packet device) */
    if (id[0] & 0x8000U) return false;

    uint32_t secs = (uint32_t)id[60] | ((uint32_t)id[61] << 16);
    bool lba48 = ((id[83] & 0x0400U) != 0);
    if ((secs == 0 || secs == 0x0FFFFFFFU) && lba48) {
        uint32_t lo = (uint32_t)id[100] | ((uint32_t)id[101] << 16);
        uint32_t hi = (uint32_t)id[102] | ((uint32_t)id[103] << 16);
        if (hi != 0 || lo > 0x0FFFFFFEU) secs = 0x0FFFFFFEU;
        else if (lo > 0) secs = lo;
    }
    uint16_t chs_cyls  = id[1];
    uint16_t chs_heads = id[3];
    uint16_t chs_spt   = id[6];
    if (secs == 0 && chs_cyls > 0 && chs_heads > 0 && chs_spt > 0) {
        secs = (uint32_t)chs_cyls * (uint32_t)chs_heads * (uint32_t)chs_spt;
    }
    if (secs == 0) return false;

    *out_secs  = secs;
    *out_lba48 = lba48;
    *out_lba28 = ((id[49] & 0x0200U) != 0) || (chs_heads == 0 || chs_spt == 0);
    *out_flush = ((id[83] & 0x2000U) != 0);
    *out_heads = (chs_heads > 0) ? chs_heads : 16;
    *out_spt   = (chs_spt > 0) ? chs_spt : 63;
    return true;
}

/* =========================================================================
 * PART 1: ATA PIO (IDE) DRIVER
 * ========================================================================= */

static void ata_delay_400ns(uint16_t ctrl) {
    (void)inb(ctrl);
    (void)inb(ctrl);
    (void)inb(ctrl);
    (void)inb(ctrl);
    (void)inb(ctrl);
}

static bool ata_wait_not_busy(uint16_t ctrl) {
    for (uint32_t i = 0; i < ATA_POLL_LIMIT; i++) {
        uint8_t st = inb(ctrl);
        if (st == 0xFF) return false;
        if (!(st & ATA_SR_BSY)) return true;
    }
    return false;
}

static bool ata_wait_ready(uint16_t io, uint16_t ctrl) {
    for (uint32_t i = 0; i < ATA_POLL_LIMIT; i++) {
        uint8_t st = inb(ctrl);
        if (st == 0xFF) return false;
        if (st & ATA_SR_BSY) continue;
        if (!(st & ATA_SR_DRQ)) {
            (void)inb((uint16_t)(io + ATA_REG_STAT));
            return true;
        }
    }
    return false;
}

static bool ata_wait_drq(uint16_t io, uint16_t ctrl) {
    ata_delay_400ns(ctrl);
    for (uint32_t i = 0; i < ATA_POLL_LIMIT; i++) {
        uint8_t st = inb(ctrl);
        if (st == 0xFF || st == 0x00) return false;
        /* Per ATA spec: NEVER inspect ERR/DF/DRQ while BSY=1 */
        if (st & ATA_SR_BSY) continue;
        if (st & (ATA_SR_ERR | ATA_SR_DF)) {
            (void)inb((uint16_t)(io + ATA_REG_STAT));
            return false;
        }
        if (st & ATA_SR_DRQ) return true;
    }
    return false;
}

static void ata_soft_reset(uint16_t io, uint16_t ctrl) {
    outb(ctrl, ATA_CTRL_SRST | ATA_CTRL_NIEN);
    for (int i = 0; i < 16; i++) (void)inb(ctrl);
    outb(ctrl, ATA_CTRL_NIEN);
    k_delay_ms(2);
    (void)ata_wait_not_busy(ctrl);
    (void)inb((uint16_t)(io + ATA_REG_STAT));
}

static void add_chan_unique(AtaChan *chans, int *cnt, uint16_t io, uint16_t ctrl) {
    if (io == 0 || ctrl == 0 || *cnt >= MAX_ATA_CHANS) return;
    for (int i = 0; i < *cnt; i++) {
        if (chans[i].io == io) return;
    }
    chans[*cnt].io = io;
    chans[*cnt].ctrl = ctrl;
    (*cnt)++;
}

static void discover_pci_ide_chans(AtaChan *chans, int *cnt) {
    for (uint8_t bus = 0; bus < 4; bus++) {
        for (uint8_t dev = 0; dev < 32; dev++) {
            uint32_t id0 = pci_read32(bus, dev, 0, 0x00);
            if ((id0 & 0xFFFFU) == 0xFFFFU) continue;

            uint32_t hdr = pci_read32(bus, dev, 0, 0x0C);
            uint8_t max_fn = ((hdr >> 16) & 0x80U) ? 8 : 1;

            for (uint8_t fn = 0; fn < max_fn; fn++) {
                uint32_t id = pci_read32(bus, dev, fn, 0x00);
                if ((id & 0xFFFFU) == 0xFFFFU) continue;

                uint32_t cls = pci_read32(bus, dev, fn, 0x08);
                if (((cls >> 24) & 0xFFU) != 0x01 || ((cls >> 16) & 0xFFU) != 0x01) continue;

                uint32_t cmd = pci_read32(bus, dev, fn, 0x04);
                if (!(cmd & 0x01U)) pci_write32(bus, dev, fn, 0x04, cmd | 0x01U);

                uint32_t b0 = pci_read32(bus, dev, fn, 0x10);
                uint32_t b1 = pci_read32(bus, dev, fn, 0x14);
                uint32_t b2 = pci_read32(bus, dev, fn, 0x18);
                uint32_t b3 = pci_read32(bus, dev, fn, 0x1C);

                if ((b0 & 1U) && (b0 & 0xFFFCU)) {
                    uint16_t io = (uint16_t)(b0 & 0xFFFCU);
                    uint16_t ctrl = ((b1 & 1U) && (b1 & 0xFFFCU)) ? (uint16_t)((b1 & 0xFFFCU) + 2U) : 0x3F6;
                    add_chan_unique(chans, cnt, io, ctrl);
                }
                if ((b2 & 1U) && (b2 & 0xFFFCU)) {
                    uint16_t io = (uint16_t)(b2 & 0xFFFCU);
                    uint16_t ctrl = ((b3 & 1U) && (b3 & 0xFFFCU)) ? (uint16_t)((b3 & 0xFFFCU) + 2U) : 0x376;
                    add_chan_unique(chans, cnt, io, ctrl);
                }
            }
        }
    }
}

static bool pio_probe_slot(uint16_t io, uint16_t ctrl, uint8_t slave, AtaDev *out) {
    k_memset(out, 0, sizeof(*out));
    if (inb((uint16_t)(io + ATA_REG_STAT)) == 0xFF && inb(ctrl) == 0xFF) return false;

    outb(ctrl, ATA_CTRL_NIEN);
    outb((uint16_t)(io + ATA_REG_DRV), slave ? 0xB0 : 0xA0);
    ata_delay_400ns(ctrl);

    uint8_t st = inb(ctrl);
    if (st == 0xFF) return false;

    outb((uint16_t)(io + ATA_REG_SECCNT), 0);
    outb((uint16_t)(io + ATA_REG_LBA0), 0);
    outb((uint16_t)(io + ATA_REG_LBA1), 0);
    outb((uint16_t)(io + ATA_REG_LBA2), 0);
    outb((uint16_t)(io + ATA_REG_CMD), ATA_CMD_ID);
    ata_delay_400ns(ctrl);

    st = inb((uint16_t)(io + ATA_REG_STAT));
    if (st == 0x00 || st == 0xFF) return false;

    uint32_t spin = 0;
    for (; spin < ATA_POLL_LIMIT; spin++) {
        st = inb(ctrl);
        if (st == 0x00 || st == 0xFF) return false;
        if (!(st & ATA_SR_BSY)) break;
    }
    if (spin >= ATA_POLL_LIMIT) return false;

    if (inb((uint16_t)(io + ATA_REG_LBA1)) != 0 ||
        inb((uint16_t)(io + ATA_REG_LBA2)) != 0) {
        return false;
    }
    if (!ata_wait_drq(io, ctrl)) return false;

    uint16_t id[256];
    for (int i = 0; i < 256; i++) id[i] = inw((uint16_t)(io + ATA_REG_DATA));
    (void)inb((uint16_t)(io + ATA_REG_STAT));

    uint32_t secs = 0;
    bool lba48 = false, lba28 = true, has_flush = false;
    uint16_t heads = 16, spt = 63;
    if (!parse_identify_words(id, &secs, &lba48, &lba28, &has_flush, &heads, &spt)) return false;

    out->kind      = DEV_KIND_PIO;
    out->io        = io;
    out->ctrl      = ctrl;
    out->slave     = slave;
    out->use_lba   = lba28;
    out->has_flush = has_flush;
    out->chs_heads = heads;
    out->chs_spt   = spt;
    out->sectors   = secs;
    return true;
}

static void pio_select_sectors(const AtaDev *dev, uint32_t lba, uint8_t count) {
    uint16_t io = dev->io;
    uint16_t ctrl = dev->ctrl;
    outb(ctrl, ATA_CTRL_NIEN);

    if (dev->use_lba) {
        outb((uint16_t)(io + ATA_REG_DRV), (uint8_t)((dev->slave ? 0xF0 : 0xE0) | ((lba >> 24) & 0x0F)));
        ata_delay_400ns(ctrl);
        (void)ata_wait_ready(io, ctrl);
        outb((uint16_t)(io + ATA_REG_ERR), 0);
        outb((uint16_t)(io + ATA_REG_SECCNT), count);
        outb((uint16_t)(io + ATA_REG_LBA0), (uint8_t)(lba & 0xFF));
        outb((uint16_t)(io + ATA_REG_LBA1), (uint8_t)((lba >> 8) & 0xFF));
        outb((uint16_t)(io + ATA_REG_LBA2), (uint8_t)((lba >> 16) & 0xFF));
    } else {
        uint32_t spt   = dev->chs_spt;
        uint32_t heads = dev->chs_heads;
        uint32_t sec   = (lba % spt) + 1U;
        uint32_t tmp   = lba / spt;
        uint32_t head  = tmp % heads;
        uint32_t cyl   = tmp / heads;
        outb((uint16_t)(io + ATA_REG_DRV), (uint8_t)((dev->slave ? 0xB0 : 0xA0) | (head & 0x0F)));
        ata_delay_400ns(ctrl);
        (void)ata_wait_ready(io, ctrl);
        outb((uint16_t)(io + ATA_REG_ERR), 0);
        outb((uint16_t)(io + ATA_REG_SECCNT), 1);
        outb((uint16_t)(io + ATA_REG_LBA0), (uint8_t)sec);
        outb((uint16_t)(io + ATA_REG_LBA1), (uint8_t)(cyl & 0xFF));
        outb((uint16_t)(io + ATA_REG_LBA2), (uint8_t)((cyl >> 8) & 0xFF));
    }
}

static bool pio_read_chunk(const AtaDev *dev, uint32_t lba, uint8_t count, uint8_t *buf) {
    uint16_t io = dev->io, ctrl = dev->ctrl;
    pio_select_sectors(dev, lba, count);
    outb((uint16_t)(io + ATA_REG_CMD), ATA_CMD_READ);
    for (uint8_t s = 0; s < count; s++) {
        if (!ata_wait_drq(io, ctrl)) return false;
        insw_rep((uint16_t)(io + ATA_REG_DATA), buf + (uint32_t)s * 512U, 256);
    }
    ata_delay_400ns(ctrl);
    if (!ata_wait_not_busy(ctrl)) return false;
    return !(inb((uint16_t)(io + ATA_REG_STAT)) & (ATA_SR_ERR | ATA_SR_DF));
}

static bool pio_write_chunk(const AtaDev *dev, uint32_t lba, uint8_t count, const uint8_t *buf) {
    uint16_t io = dev->io, ctrl = dev->ctrl;
    pio_select_sectors(dev, lba, count);
    outb((uint16_t)(io + ATA_REG_CMD), ATA_CMD_WRITE);
    for (uint8_t s = 0; s < count; s++) {
        if (!ata_wait_drq(io, ctrl)) return false;
        outsw_rep((uint16_t)(io + ATA_REG_DATA), buf + (uint32_t)s * 512U, 256);
    }
    ata_delay_400ns(ctrl);
    if (!ata_wait_not_busy(ctrl)) return false;
    return !(inb((uint16_t)(io + ATA_REG_STAT)) & (ATA_SR_ERR | ATA_SR_DF));
}

/* =========================================================================
 * PART 2: AHCI (SATA) MMIO + DMA DRIVER (VirtualBox / QEMU Q35 / PC)
 * ========================================================================= */

static bool ahci_stop_port(volatile uint32_t *port) {
    port[PX_CMD] &= ~PX_CMD_ST;
    for (uint32_t i = 0; i < ATA_POLL_LIMIT; i++) {
        if (!(port[PX_CMD] & PX_CMD_CR)) break;
    }
    port[PX_CMD] &= ~PX_CMD_FRE;
    for (uint32_t i = 0; i < ATA_POLL_LIMIT; i++) {
        if (!(port[PX_CMD] & PX_CMD_FR)) break;
    }
    return !(port[PX_CMD] & (PX_CMD_CR | PX_CMD_FR));
}

static void ahci_start_port(volatile uint32_t *port) {
    for (uint32_t i = 0; i < ATA_POLL_LIMIT; i++) {
        if (!(port[PX_CMD] & PX_CMD_CR)) break;
    }
    port[PX_CMD] |= (PX_CMD_FRE | PX_CMD_SUD | PX_CMD_POD);
    mb();
    port[PX_CMD] |= PX_CMD_ST;
    mb();
}

static bool ahci_activate_port(uint32_t port_mmio) {
    if (s_ahci_active_mmio == port_mmio) return true;
    if (s_ahci_active_mmio != 0) {
        (void)ahci_stop_port((volatile uint32_t *)s_ahci_active_mmio);
        s_ahci_active_mmio = 0;
    }
    volatile uint32_t *port = (volatile uint32_t *)port_mmio;
    if (!ahci_stop_port(port)) return false;

    k_memset(s_ahci_clb, 0, 1024);
    k_memset(s_ahci_fb, 0, 256);
    k_memset(s_ahci_ctbl, 0, 256);

    port[PX_CLB]  = (uint32_t)(uintptr_t)s_ahci_clb;
    port[PX_CLBU] = 0;
    port[PX_FB]   = (uint32_t)(uintptr_t)s_ahci_fb;
    port[PX_FBU]  = 0;
    port[PX_IE]   = 0;
    port[PX_SERR] = 0xFFFFFFFFU;
    port[PX_IS]   = 0xFFFFFFFFU;
    ahci_start_port(port);
    s_ahci_active_mmio = port_mmio;
    return true;
}

static bool ahci_exec_cmd(uint32_t port_mmio,
                          uint8_t cmd, uint32_t lba, uint16_t sec_cnt,
                          bool is_write, uint32_t byte_len) {
    if (!ahci_activate_port(port_mmio)) return false;
    volatile uint32_t *port = (volatile uint32_t *)port_mmio;

    /* Wait until port is not busy and slot 0 is free */
    for (uint32_t i = 0; i < ATA_POLL_LIMIT; i++) {
        if (!(port[PX_TFD] & (ATA_SR_BSY | ATA_SR_DRQ)) && !(port[PX_CI] & 1U)) break;
        if (i + 1 == ATA_POLL_LIMIT) return false;
    }

    port[PX_IS] = 0xFFFFFFFFU;
    port[PX_SERR] = 0xFFFFFFFFU;

    uint32_t *hdr  = (uint32_t *)(void *)s_ahci_clb;
    uint8_t  *ctbl = s_ahci_ctbl;

    k_memset(hdr, 0, 32);
    k_memset(ctbl, 0, 256);

    /* Command Header 0: CFL=5 DWORDs (20B Reg H2D FIS), W, PRDTL */
    uint32_t flags = 5U;
    if (is_write) flags |= (1U << 6);
    if (byte_len > 0) flags |= (1U << 16);
    hdr[0] = flags;
    hdr[1] = 0;
    hdr[2] = (uint32_t)(uintptr_t)ctbl;
    hdr[3] = 0;

    /* Register H2D FIS (type 0x27) */
    ctbl[0] = 0x27;
    ctbl[1] = 0x80;
    ctbl[2] = cmd;
    ctbl[4] = (uint8_t)(lba & 0xFF);
    ctbl[5] = (uint8_t)((lba >> 8) & 0xFF);
    ctbl[6] = (uint8_t)((lba >> 16) & 0xFF);
    if (cmd == ATA_CMD_READ_EXT || cmd == ATA_CMD_WRITE_EXT) {
        ctbl[7] = 0x40;
        ctbl[8] = (uint8_t)((lba >> 24) & 0xFF);
    } else if (cmd == ATA_CMD_READ_DMA || cmd == ATA_CMD_WRITE_DMA) {
        ctbl[7] = (uint8_t)(0x40 | ((lba >> 24) & 0x0F));
    }
    ctbl[12] = (uint8_t)(sec_cnt & 0xFF);
    ctbl[13] = (uint8_t)((sec_cnt >> 8) & 0xFF);

    if (byte_len > 0) {
        uint32_t *prdt = (uint32_t *)(void *)(ctbl + 0x80);
        prdt[0] = (uint32_t)(uintptr_t)s_ahci_dma;
        prdt[1] = 0;
        prdt[2] = 0;
        prdt[3] = (byte_len - 1U);
    }

    mb();
    port[PX_CI] = 1U;
    mb();

    for (uint32_t i = 0; i < ATA_POLL_LIMIT * 4U; i++) {
        uint32_t is = port[PX_IS];
        if (is & (1U << 30)) {
            port[PX_IS] = 0xFFFFFFFFU;
            return false;
        }
        if (!(port[PX_CI] & 1U)) break;
        if (i + 1 == ATA_POLL_LIMIT * 4U) return false;
    }

    mb();
    uint32_t tfd = port[PX_TFD];
    port[PX_IS] = 0xFFFFFFFFU;
    return !(tfd & (ATA_SR_ERR | ATA_SR_DF));
}

static bool ahci_probe_port(uint32_t port_mmio, uint8_t port_num, AtaDev *out) {
    volatile uint32_t *port = (volatile uint32_t *)port_mmio;

    uint32_t ssts = port[PX_SSTS];
    uint8_t det = (uint8_t)(ssts & 0x0FU);
    uint8_t ipm = (uint8_t)((ssts >> 8) & 0x0FU);
    if (det != 3 || ipm != 1) return false;

    uint32_t sig = port[PX_SIG];
    if (sig == SATA_SIG_ATAPI || sig == SATA_SIG_SEMB || sig == SATA_SIG_PM) return false;
    if (sig != SATA_SIG_ATA && sig != 0) return false;

    k_memset(s_ahci_dma, 0, 512);
    if (!ahci_exec_cmd(port_mmio, ATA_CMD_ID, 0, 0, false, 512)) return false;

    uint16_t id[256];
    k_memcpy(id, s_ahci_dma, 512);

    uint32_t secs = 0;
    bool lba48 = false, lba28 = true, has_flush = false;
    uint16_t heads = 16, spt = 63;
    if (!parse_identify_words(id, &secs, &lba48, &lba28, &has_flush, &heads, &spt)) return false;

    k_memset(out, 0, sizeof(*out));
    out->kind           = DEV_KIND_AHCI;
    out->slave          = port_num;
    out->use_lba        = lba48;
    out->has_flush      = has_flush;
    out->ahci_port_mmio = port_mmio;
    out->sectors        = secs;
    return true;
}

static void discover_ahci_devs(int *found) {
    for (uint8_t bus = 0; bus < 8 && *found < MAX_ATA_DEVS; bus++) {
        for (uint8_t dev = 0; dev < 32 && *found < MAX_ATA_DEVS; dev++) {
            uint32_t id0 = pci_read32(bus, dev, 0, 0x00);
            if ((id0 & 0xFFFFU) == 0xFFFFU) continue;

            uint32_t hdr = pci_read32(bus, dev, 0, 0x0C);
            uint8_t max_fn = ((hdr >> 16) & 0x80U) ? 8 : 1;

            for (uint8_t fn = 0; fn < max_fn && *found < MAX_ATA_DEVS; fn++) {
                uint32_t id = pci_read32(bus, dev, fn, 0x00);
                if ((id & 0xFFFFU) == 0xFFFFU) continue;

                uint32_t cls = pci_read32(bus, dev, fn, 0x08);
                uint8_t base_cls = (uint8_t)(cls >> 24);
                uint8_t sub_cls  = (uint8_t)(cls >> 16);
                if (base_cls != 0x01 || sub_cls != 0x06) continue;

                uint32_t cmd = pci_read32(bus, dev, fn, 0x04);
                pci_write32(bus, dev, fn, 0x04, cmd | 0x06U);

                uint32_t abar = pci_read32(bus, dev, fn, 0x24) & 0xFFFFFFF0U;
                if (abar == 0 || abar == 0xFFFFFFF0U) continue;

                volatile uint32_t *hba = (volatile uint32_t *)abar;
                hba[HBA_GHC] = (hba[HBA_GHC] | (1U << 31)) & ~(1U << 1);
                mb();

                uint32_t pi = hba[HBA_PI];
                for (uint8_t p = 0; p < 32 && *found < MAX_ATA_DEVS; p++) {
                    if (!(pi & (1U << p))) continue;
                    AtaDev tmp;
                    uint32_t pmmio = abar + 0x100U + (uint32_t)p * 0x80U;
                    if (ahci_probe_port(pmmio, p, &tmp)) {
                        s_devs[(*found)++] = tmp;
                    }
                }
            }
        }
    }
}

/* =========================================================================
 * PUBLIC UNIFIED STORAGE API (IDE PIO + AHCI SATA, C: .. Z:)
 * ========================================================================= */

void ata_rescan(void) {
    if (s_ahci_active_mmio != 0) {
        (void)ahci_stop_port((volatile uint32_t *)s_ahci_active_mmio);
        s_ahci_active_mmio = 0;
    }
    k_memset(s_devs, 0, sizeof(s_devs));
    s_inited = true;

    int found = 0;

    /* 1) Scan Legacy Primary/Secondary IDE + PCI Native IDE */
    AtaChan chans[MAX_ATA_CHANS];
    int chan_cnt = 0;
    add_chan_unique(chans, &chan_cnt, 0x1F0, 0x3F6);
    add_chan_unique(chans, &chan_cnt, 0x170, 0x376);
    discover_pci_ide_chans(chans, &chan_cnt);

    for (int c = 0; c < chan_cnt && found < MAX_ATA_DEVS; c++) {
        uint16_t io = chans[c].io, ctrl = chans[c].ctrl;
        uint8_t st = inb((uint16_t)(io + ATA_REG_STAT));
        if (st == 0xFF && inb(ctrl) == 0xFF) continue;

        outb(ctrl, ATA_CTRL_NIEN);
        if (st & (ATA_SR_BSY | ATA_SR_DRQ)) ata_soft_reset(io, ctrl);

        for (uint8_t slv = 0; slv < 2 && found < MAX_ATA_DEVS; slv++) {
            AtaDev tmp;
            if (pio_probe_slot(io, ctrl, slv, &tmp)) {
                s_devs[found++] = tmp;
            }
        }
    }

    /* 2) Scan PCI AHCI SATA controllers (C:..Z:) */
    if (found < MAX_ATA_DEVS) {
        discover_ahci_devs(&found);
    }
}

void ata_init(void) {
    if (!s_inited) ata_rescan();
}

bool ata_identify(uint8_t drv, uint32_t *out_sectors) {
    ata_init();
    if (drv >= MAX_ATA_DEVS || s_devs[drv].kind == DEV_KIND_NONE) return false;
    if (out_sectors) *out_sectors = s_devs[drv].sectors;
    return true;
}

bool ata_read_sectors(uint8_t drv, uint32_t lba, uint8_t count, void *buf) {
    ata_init();
    if (drv >= MAX_ATA_DEVS || s_devs[drv].kind == DEV_KIND_NONE) return false;
    if (count == 0 || lba >= 0x0FFFFFFFU) return false;
    if (lba + (uint32_t)count > s_devs[drv].sectors) return false;

    AtaDev *dev = &s_devs[drv];
    uint8_t *bbuf = (uint8_t *)buf;

    if (dev->kind == DEV_KIND_AHCI) {
        uint8_t rcmd = dev->use_lba ? ATA_CMD_READ_EXT : ATA_CMD_READ_DMA;
        uint8_t done = 0;
        while (done < count) {
            uint32_t rem = (uint32_t)(count - done);
            uint8_t ch = (rem > AHCI_DMA_MAX_SECS) ? (uint8_t)AHCI_DMA_MAX_SECS : (uint8_t)rem;
            uint32_t blen = (uint32_t)ch * 512U;
            bool ok = false;
            for (int attempt = 0; attempt < 3; attempt++) {
                if (ahci_exec_cmd(dev->ahci_port_mmio, rcmd, lba + done, ch, false, blen)) {
                    k_memcpy(bbuf + (uint32_t)done * 512U, s_ahci_dma, blen);
                    ok = true;
                    break;
                }
            }
            if (!ok) return false;
            done = (uint8_t)(done + ch);
        }
        return true;
    }

    /* Fast multi-sector LBA PIO burst (up to 16 sectors), fallback to 1-sector on error */
    uint8_t done = 0;
    while (done < count) {
        uint8_t ch = (dev->use_lba && (count - done) > 1)
                     ? ((count - done > 16) ? 16 : (uint8_t)(count - done))
                     : 1;
        if (pio_read_chunk(dev, lba + done, ch, bbuf + (uint32_t)done * 512U)) {
            done = (uint8_t)(done + ch);
            continue;
        }
        ata_soft_reset(dev->io, dev->ctrl);
        /* Safe single-sector retry fallback */
        for (uint8_t s = 0; s < ch; s++) {
            bool ok = false;
            for (int attempt = 0; attempt < 3; attempt++) {
                if (pio_read_chunk(dev, lba + done + s, 1, bbuf + (uint32_t)(done + s) * 512U)) {
                    ok = true;
                    break;
                }
                ata_soft_reset(dev->io, dev->ctrl);
            }
            if (!ok) return false;
        }
        done = (uint8_t)(done + ch);
    }
    return true;
}

bool ata_write_sectors(uint8_t drv, uint32_t lba, uint8_t count, const void *buf) {
    ata_init();
    if (drv >= MAX_ATA_DEVS || s_devs[drv].kind == DEV_KIND_NONE) return false;
    if (count == 0 || lba >= 0x0FFFFFFFU) return false;
    if (lba + (uint32_t)count > s_devs[drv].sectors) return false;

    AtaDev *dev = &s_devs[drv];
    const uint8_t *bbuf = (const uint8_t *)buf;

    if (dev->kind == DEV_KIND_AHCI) {
        uint8_t wcmd = dev->use_lba ? ATA_CMD_WRITE_EXT : ATA_CMD_WRITE_DMA;
        uint8_t done = 0;
        while (done < count) {
            uint32_t rem = (uint32_t)(count - done);
            uint8_t ch = (rem > AHCI_DMA_MAX_SECS) ? (uint8_t)AHCI_DMA_MAX_SECS : (uint8_t)rem;
            uint32_t blen = (uint32_t)ch * 512U;
            k_memcpy(s_ahci_dma, bbuf + (uint32_t)done * 512U, blen);
            bool ok = false;
            for (int attempt = 0; attempt < 3; attempt++) {
                if (ahci_exec_cmd(dev->ahci_port_mmio, wcmd, lba + done, ch, true, blen)) {
                    ok = true;
                    break;
                }
            }
            if (!ok) return false;
            done = (uint8_t)(done + ch);
        }
        return true;
    }

    uint8_t done = 0;
    while (done < count) {
        uint8_t ch = (dev->use_lba && (count - done) > 1)
                     ? ((count - done > 16) ? 16 : (uint8_t)(count - done))
                     : 1;
        if (pio_write_chunk(dev, lba + done, ch, bbuf + (uint32_t)done * 512U)) {
            done = (uint8_t)(done + ch);
            continue;
        }
        ata_soft_reset(dev->io, dev->ctrl);
        for (uint8_t s = 0; s < ch; s++) {
            bool ok = false;
            for (int attempt = 0; attempt < 3; attempt++) {
                if (pio_write_chunk(dev, lba + done + s, 1, bbuf + (uint32_t)(done + s) * 512U)) {
                    ok = true;
                    break;
                }
                ata_soft_reset(dev->io, dev->ctrl);
            }
            if (!ok) return false;
        }
        done = (uint8_t)(done + ch);
    }
    return true;
}

void ata_flush(uint8_t drv) {
    if (drv >= MAX_ATA_DEVS || s_devs[drv].kind == DEV_KIND_NONE) return;
    AtaDev *dev = &s_devs[drv];
    if (!dev->has_flush) return;

    if (dev->kind == DEV_KIND_AHCI) {
        if (!ahci_exec_cmd(dev->ahci_port_mmio, ATA_CMD_FLUSH, 0, 0, false, 0)) {
            dev->has_flush = false;
        }
        return;
    }

    outb((uint16_t)(dev->io + ATA_REG_DRV), dev->slave ? 0xF0 : 0xE0);
    ata_delay_400ns(dev->ctrl);
    if (ata_wait_not_busy(dev->ctrl)) {
        outb((uint16_t)(dev->io + ATA_REG_CMD), ATA_CMD_FLUSH);
        ata_delay_400ns(dev->ctrl);
        (void)ata_wait_not_busy(dev->ctrl);
        if (inb((uint16_t)(dev->io + ATA_REG_STAT)) & ATA_SR_ERR) dev->has_flush = false;
    }
}
