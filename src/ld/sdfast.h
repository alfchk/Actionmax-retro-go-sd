/* sdfast.h : lecture rapide du .gwld (inclus par main.c), ecrit pour ce core.
   Le pilote du firmware lit la carte a ~1,7 Mo/s (bus a 32 MHz = 4 Mo/s, mais octet par octet, secteur de FAT relu a chaque
   cluster). Ici : memes commandes de LECTURE (CMD17/CMD18/CMD12), registres SPI1 par mots de 32 bits, clusters contigus lus
   d'une traite. Aucune ecriture sur la carte ; le FatFs du firmware n'est pas touche. Active seulement si tout est reconnu
   (SPI1, carte partitionnee exFAT ou FAT32, debut du fichier identique) ; au moindre echec : lecture normale. */
#ifndef HOST_BUILD
typedef struct { volatile uint32_t CR1, CR2, CFG1, CFG2, IER, SR, IFCR, AUTOCR, TXDR, r0[3], RXDR; } sf_spi_t;
#define SF_SPI   ((sf_spi_t *)0x40013000u)
#define SF_GPIOB 0x58020400u
#define SF_REG(a) (*(volatile uint32_t *)(a))
enum { SF_OFF = 0, SF_ON = 1 };
static uint8_t  sf_state, sf_shift, sf_fat32;          /* sf_shift : secteurs par cluster (log2) */
static uint32_t sf_fat, sf_heap, sf_fatl;              /* premier secteur de la FAT, des donnees ; secteur de FAT en memoire */
static uint32_t sf_fbuf[128];
static struct { uint32_t k, clust; } sf_mark[64];      /* reperes : cluster numero k du fichier */
volatile uint32_t ld_sf_dbg[8] __attribute__((used)); /* etat, lectures, echecs, derniere etape, essais rates, secteur, code (R1 << 8 | jeton), rang */

/* echange de n octets (n <= 512) : rx NULL = jete, emet toujours 0xFF (ou tx) */
static bool sf_xfer(const uint8_t *tx, uint8_t *rx, uint32_t n)
{
    sf_spi_t *const s = SF_SPI;
    s->CR1 &= ~1u;
    s->IFCR = 0xFF8;
    s->CR2 = n;
    s->CR1 |= 1u; s->CR1 |= 1u << 9;                   /* SPE, CSTART */
    uint32_t t = 0, r = 0;
    const uint32_t c0 = common_emu_get_dwt_cycles();
    while (r < n) {
        const uint32_t sr = s->SR;
        if (t < n && t - r <= 8 && (sr & 2)) {         /* TXP ; au plus 12 octets dans les 16 du FIFO */
            if (n - t >= 4) { uint32_t w = 0xFFFFFFFFu; if (tx) memcpy(&w, tx + t, 4); s->TXDR = w; t += 4; }
            else { *(volatile uint8_t *)&s->TXDR = tx ? tx[t] : 0xFF; t++; }
        }
        if (n - r >= 4) { if (sr & (1u << 15)) { const uint32_t w = s->RXDR; if (rx) memcpy(rx + r, &w, 4); r += 4; } }
        else if (sr & 1) { const uint8_t b = *(volatile uint8_t *)&s->RXDR; if (rx) rx[r] = b; r++; }
        if (common_emu_get_dwt_cycles() - c0 > 3400000u) break;     /* 10 ms */
    }
    while (!(s->SR & 8) && common_emu_get_dwt_cycles() - c0 < 3400000u) ;   /* EOT */
    s->IFCR = 0xFF8;
    s->CR1 &= ~1u;
    return r == n;
}
static uint8_t sf_byte(void) { uint8_t b = 0; sf_xfer(NULL, &b, 1); return b; }
static void sf_cs(bool on) { SF_REG(SF_GPIOB + 0x18) = on ? 1u << 25 : 1u << 9; __asm volatile("dsb"); }
static bool sf_ready(void)
{
    const uint32_t c0 = common_emu_get_dwt_cycles();
    while (sf_byte() != 0xFF) if (common_emu_get_dwt_cycles() - c0 > 34000000u) return false;   /* 100 ms */
    return true;
}
static uint8_t sf_cmd(uint8_t cmd, uint32_t arg)
{
    if (cmd != 12 && !sf_ready()) return 0xFF;
    const uint8_t c[6] = { (uint8_t)(0x40 | cmd), (uint8_t)(arg >> 24), (uint8_t)(arg >> 16), (uint8_t)(arg >> 8), (uint8_t)arg, 1 };
    sf_xfer(c, NULL, 6);
    if (cmd == 12) sf_byte();
    uint8_t r = 0xFF;
    for (int i = 0; i < 32 && (r & 0x80); i++) r = sf_byte();
    return r;
}
/* secteurs consecutifs (carte SDHC/SDXC : adresses en blocs) */
static bool sf_read1(uint32_t lba, uint8_t *b, uint32_t n)
{
    bool ok = false;
    sf_cs(true);
    const uint8_t r1 = sf_cmd(n > 1 ? 18 : 17, lba);
    ld_sf_dbg[6] = (uint32_t)r1 << 8 | 0xEE;
    if (r1 == 0) {
        ok = true;
        for (uint32_t i = 0; i < n && ok; i++, b += 512) {
            const uint32_t c0 = common_emu_get_dwt_cycles();
            uint8_t t;
            while ((t = sf_byte()) == 0xFF && common_emu_get_dwt_cycles() - c0 < 34000000u) ;
            ok = t == 0xFE && sf_xfer(NULL, b, 512) && sf_xfer(NULL, NULL, 2);
            if (!ok) { ld_sf_dbg[6] = t; ld_sf_dbg[7] = i; }
        }
        if (n > 1) { sf_cmd(12, 0); if (!sf_ready()) ok = false; }
    }
    sf_cs(false);
    sf_byte();
    return ok;
}
/* une lecture ratee (faux contact, carte occupee) est refaite : 4 essais */
static bool sf_read(uint32_t lba, uint8_t *b, uint32_t n)
{
    for (int k = 0; k < 4; k++) {
        if (sf_read1(lba, b, n)) return true;
        ld_sf_dbg[4]++; ld_sf_dbg[5] = lba;
        wdog_busy();
        sf_cs(true); sf_cmd(12, 0); sf_ready(); sf_cs(false); wdog_busy();      /* la carte termine ce qu elle faisait */
        for (int i = 0; i < 16; i++) sf_byte();
    }
    return false;
}
static void sf_fail(int step) { sf_state = SF_OFF; ld_sf_dbg[0] = 0; ld_sf_dbg[2]++; ld_sf_dbg[3] = (uint32_t)step; sf_cs(false); sf_byte(); }
static uint32_t sf_next(uint32_t c)
{
    const uint32_t l = sf_fat + (c >> 7);
    if (sf_fatl != l) { sf_fatl = 0; if (!sf_read(l, (uint8_t *)sf_fbuf, 1)) return 0; sf_fatl = l; }
    c = sf_fbuf[c & 127];
    if (sf_fat32) c &= 0x0FFFFFFF;
    return c >= 2 && c < 0x0FFFFFF0u ? c : 0;
}
/* cluster numero k du fichier : depuis le repere le plus proche (cases de 8 clusters, puis carte de 1 Mo) */
static uint32_t sf_clust(uint32_t k)
{
    uint32_t bk = 0, c = cl_sclust;
    if (clmap) for (uint32_t m = k >> (11 - sf_shift) ; m >= 1; m--) {
        if (m > clmap_done) continue;
        const uint32_t mk = (clmap[(m - 1) * 2] - 1) >> (9 + sf_shift);
        if (mk <= k) { bk = mk; c = clmap[(m - 1) * 2 + 1]; break; }
    }
    for (uint32_t t = 0; t < 2; t++) {
        const uint32_t i = ((k >> 3) - t) & 63;
        if (sf_mark[i].clust && sf_mark[i].k <= k && sf_mark[i].k >> 3 == (k >> 3) - t && sf_mark[i].k >= bk) { bk = sf_mark[i].k; c = sf_mark[i].clust; break; }
    }
    while (bk < k && c) { c = sf_next(c); bk++; }
    const uint32_t i = (k >> 3) & 63;
    if (c && (sf_mark[i].k >> 3 != k >> 3 || !sf_mark[i].clust || k < sf_mark[i].k)) { sf_mark[i].k = k; sf_mark[i].clust = c; }
    return c;
}
/* octets [off, off+n[ du .gwld : b recoit les secteurs entiers ; rend l'adresse du premier octet demande, NULL si echec */
static uint8_t *sf_file(uint32_t off, uint8_t *b, uint32_t n)
{
    if (sf_state != SF_ON) return NULL;
    uint32_t s = off >> 9, left = ((off + n - 1) >> 9) - s + 1;
    uint8_t *p = b;
    const uint32_t spc = 1u << sf_shift;
    uint32_t k = s >> sf_shift, c = sf_clust(k);
    while (left) {
        if (c < 2) { sf_fail(1); return NULL; }
        const uint32_t lba = sf_heap + ((c - 2) << sf_shift) + (s & (spc - 1));
        uint32_t m = spc - (s & (spc - 1));
        uint32_t nc = 0;
        while (m < left) {                             /* clusters suivants contigus : meme commande */
            nc = sf_next(c); k++;
            if (nc != c + 1) break;
            c = nc; nc = 0; m += spc;
        }
        if (m > left) m = left;
        if (!sf_read(lba, p, m)) { sf_fail(2); return NULL; }
        p += m * 512; s += m; left -= m; c = nc;
    }
    ld_sf_dbg[1]++;
    return b + (off & 511);
}
/* reconnait la carte et verifie que le debut du fichier est bien celui lu par le firmware ; work : 1 Ko au moins */
static void sf_init(uint8_t *work)
{
    sf_state = SF_OFF; sf_fatl = 0;
    memset(sf_mark, 0, sizeof(sf_mark));
    ld_sf_dbg[3] = 10;
    if (!clmap || clmap_done + 1 < clmap_n) return;
    /* SPI1 en marche, 8 bits, maitre ; PB9 (CS) en sortie et relache ; PA15 (alimentation) a 1 */
    if (!(RCC->APB2ENR & RCC_APB2ENR_SPI1EN)) { ld_sf_dbg[3] = 11; return; }
    if ((SF_SPI->CFG1 & 0x1F) != 7 || !(SF_SPI->CFG2 >> 22 & 1) || (SF_REG(SF_GPIOB) >> 18 & 3) != 1 || !(SF_REG(SF_GPIOB + 0x14) >> 9 & 1) ||
        (SF_REG(0x58020000u) >> 30 & 3) != 1 || !(SF_REG(0x58020014u) >> 15 & 1)) { ld_sf_dbg[3] = 12; return; }
    if (!sf_read(0, work, 1) || work[510] != 0x55 || work[511] != 0xAA) { sf_fail(13); return; }
    uint32_t part = 0;
    if (memcmp(work + 3, "EXFAT   ", 8) && memcmp(work + 82, "FAT32   ", 8)) {
        part = rd32(work + 0x1C6);
        if (!part || !sf_read(part, work, 1)) { sf_fail(14); return; }
    }
    if (!memcmp(work + 3, "EXFAT   ", 8)) {
        if (work[108] != 9) { sf_fail(15); return; }
        sf_fat32 = 0; sf_shift = work[109];
        sf_fat = part + rd32(work + 80); sf_heap = part + rd32(work + 88);
    } else if (!memcmp(work + 82, "FAT32   ", 8)) {
        sf_fat32 = 1; sf_shift = 0;
        while ((1u << sf_shift) < work[13]) sf_shift++;
        sf_fat = part + (work[14] | work[15] << 8); sf_heap = sf_fat + work[16] * rd32(work + 36);
    } else { sf_fail(16); return; }
    if (sf_shift < 3 || sf_shift > 11) { sf_fail(17); return; }
    sf_state = SF_ON;
    /* controle : en-tete et table par les deux chemins, puis une image loin dans le fichier */
    uint32_t a[4], t2[2];
    uint8_t *p = sf_file(0, work, 16);
    if (!p || (memcpy(a, p, 16), a[0] != hdr.magic || a[2] != hdr.frames)) { sf_fail(18); return; }
    const uint32_t i = hdr.frames / 2;
    p = sf_file(table_pos + i * 4, work, 8);
    if (!p) return;
    memcpy(t2, p, 8);
    uint32_t len = 0;
    vseek(t2[0]);
    if (fread(&len, 4, 1, gwld_file) != 1) { sf_fail(19); return; }
    vpos[vcur] += 4; stream_next_idx = -1;
    p = sf_file(t2[0], work, 8);
    if (!p || rd32(p) != len || len + 4 + N_SMP * 2 != t2[1] - t2[0]) { sf_fail(20); return; }
    ld_sf_dbg[0] = 1; ld_sf_dbg[3] = 0;
}
#endif
