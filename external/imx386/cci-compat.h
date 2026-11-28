/* SPDX-License-Identifier: GPL-2.0 */
/* Minimal 8/16-bit CCI helpers for the accepted Linux 6.0 kernel. */
#include <linux/regmap.h>

#define CCI_REG8(addr) ((addr) | (1U << 16))
#define CCI_REG16(addr) ((addr) | (2U << 16))
struct cci_reg_sequence { u32 reg; u64 val; };

static struct regmap *devm_cci_regmap_init_i2c(struct i2c_client *client,
                                             unsigned int bits)
{
    struct regmap_config cfg = {
        .reg_bits = bits,
        .val_bits = 8,
        .reg_format_endian = REGMAP_ENDIAN_BIG,
        .cache_type = REGCACHE_NONE,
    };
    return devm_regmap_init_i2c(client, &cfg);
}

static int cci_write(struct regmap *map, u32 reg, u64 value, int *error)
{
    unsigned int size = reg >> 16;
    u8 data[2];
    int ret;
    if (error && *error)
        return *error;
    if (size != 1 && size != 2)
        return -EINVAL;
    data[0] = size == 2 ? value >> 8 : value;
    data[1] = value;
    ret = regmap_bulk_write(map, reg & 0xffff, data, size);
    if (error)
        *error = ret;
    return ret;
}

static int cci_read(struct regmap *map, u32 reg, u64 *value, int *error)
{
    unsigned int size = reg >> 16;
    u8 data[2];
    int ret;
    if (error && *error)
        return *error;
    if (size != 1 && size != 2)
        return -EINVAL;
    ret = regmap_bulk_read(map, reg & 0xffff, data, size);
    if (!ret)
        *value = size == 2 ? (data[0] << 8) | data[1] : data[0];
    if (error)
        *error = ret;
    return ret;
}

static int cci_multi_reg_write(struct regmap *map,
                               const struct cci_reg_sequence *regs,
                               unsigned int count, int *error)
{
    unsigned int i;
    int ret = error ? *error : 0;
    for (i = 0; i < count && !ret; i++)
        ret = cci_write(map, regs[i].reg, regs[i].val, NULL);
    if (error)
        *error = ret;
    return ret;
}
