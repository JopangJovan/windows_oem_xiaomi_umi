/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The Mi 10's Android charging protections (device tree + smb5 / step-chg-jeita). No Windows types: testable on the host.
 *  - JEITA by battery temperature, with Android's hysteresis (0.5 degC up to 15 degC, 2 degC above, on the way down)
 *  - float voltage 4.40 V without FFC fast charge (this driver has none), 4.10 V from 45 degC
 *  - at most 2 A: Android's limit for a battery it cannot authenticate (mi,fcc-batt-unverify-ua). Android's voltage
 *    steps (4.68 A and 3.74 A) are above that and are left out.
 *  - USB connector: input off from 70 degC until it is back at 60 degC */
#define GUARD_FCC_MAX_MA 2000
#define GUARD_OVER_MV    100 /* this far above the float voltage: stop (Android's warm-battery hysteresis) */

#define HOLD_UNKNOWN 0x01u /* a reading or a charger write failed */
#define HOLD_TEMP    0x02u /* battery below 0.1 or above 58 degC */
#define HOLD_VOLTAGE 0x04u
#define HOLD_PORT    0x08u /* connector too hot: input off too */
#define HOLD_CHARGER 0x10u /* the charger's own hard temperature limit or battery over-voltage */

struct guard_zone { int high, fcc_ma, fv_mv; };
/* upper end of each zone in 0.1 degC */
static const struct guard_zone guard_zones[] = {
    {0, 0, 4400},      {50, 936, 4400},    {100, 1872, 4400}, {150, 2808, 4400},
    {450, 6000, 4400}, {580, 3276, 4100},  {32767, 0, 4100},
};

struct guard { int started, zone, over, port_hot; unsigned hold; int fcc_ma, fv_mv; };

static int guard_zone_of(int t)
{
    int i = 0;
    while (t > guard_zones[i].high)
        i++;
    return i;
}

/* Returns HOLD_*, 0 = charge with g->fcc_ma and g->fv_mv. */
static unsigned charge_guard(struct guard *g, int readings_ok, int temp_dc, int mv, int port_dc, int charger_fault)
{
    if (!readings_ok) {
        g->fcc_ma = 0;
        g->fv_mv = 4100;
        return g->hold |= HOLD_UNKNOWN;
    }
    int z = guard_zone_of(temp_dc);
    if (g->started && z == g->zone - 1 && temp_dc > guard_zones[z].high - (temp_dc <= 150 ? 5 : 20))
        z = g->zone;
    g->zone = z;
    g->started = 1;
    g->fv_mv = guard_zones[z].fv_mv;
    g->fcc_ma = guard_zones[z].fcc_ma > GUARD_FCC_MAX_MA ? GUARD_FCC_MAX_MA : guard_zones[z].fcc_ma;

    if (mv >= g->fv_mv + GUARD_OVER_MV)
        g->over = 1;
    else if (mv <= g->fv_mv)
        g->over = 0;
    g->port_hot = port_dc >= 700 || (g->port_hot && port_dc > 600);

    g->hold = (g->fcc_ma ? 0 : HOLD_TEMP) | (g->over ? HOLD_VOLTAGE : 0) | (g->port_hot ? HOLD_PORT : 0) |
              (charger_fault ? HOLD_CHARGER : 0);
    return g->hold;
}

/* Connector thermistor (100k NTC, ratiometric), Linux adcmap_100k_104ef_104fb_1875_vref: microvolts -> 0.1 degC */
static int guard_port_temp(unsigned uv)
{
    static const unsigned mv[] = {1831000, 1761000, 1616000, 1463000, 1370000, 1268000, 1160000, 1049000, 937000,
                                  828000,  726000,  630000,  544000,  467000,  399000,  340000,  290000,  247000,
                                  209000,  179000,  153000,  130000,  112000,  96000,   46000};
    static const int dc[] = {-400, -250, -100, 0,   50,  100, 150, 200, 250, 300, 350, 400,  450,
                             500,  550,  600,  650, 700, 750, 800, 850, 900, 950, 1000, 1250};
    int n = (int)(sizeof(mv) / sizeof(mv[0])), i = 1;
    if (uv >= mv[0])
        return dc[0];
    while (i < n && uv < mv[i])
        i++;
    if (i == n)
        return dc[n - 1];
    return dc[i - 1] + (int)((long long)(mv[i - 1] - uv) * (dc[i] - dc[i - 1]) / (long long)(mv[i - 1] - mv[i]));
}
