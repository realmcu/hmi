/* ================================================================
 * QMA6100P 3-axis accelerometer POSIX driver (QST, I2C addrs 0x12/0x13).
 *
 * The watch board under test responds at 0x12 with CHIP_ID 0x90 instead of
 * the SC7A20 expected by the schematic. Registers (QMA6100P datasheet
 * Rev A1):
 *   0x00 CHIP_ID (0x90), 0x01..0x06 X/Y/Z 14-bit data (LSB first, >>2),
 *   0x0F FSR (1=2g,2=4g,4=8g,8=16g), 0x10 BW (bits4:0 ODR code),
 *   0x11 PM (bit7 MODE_BIT, bits3:0 MCLK_SEL), 0x36 soft reset (0xB6).
 *
 * FIFO is left unsupported: the health worker falls back to polling at its
 * configured ODR (25 Hz), which is enough for the 0x17 debug window.
 *
 * The chip's NVM image trims (GAIN_X 0x3B, GAIN_Y 0x3C, GAIN_Z 0x3D/0x37)
 * scale the raw axes below datasheet sensitivity; without host-side
 * compensation a resting board reads only ~0.6-0.7 g. They are applied as
 * gain = (256 - GAIN_X/Y) / 256 and (512 - GAIN_Z) / 512.
 * ================================================================ */

#include "posix.h"
#include "posix_init.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_gsensor.h"
#include "ioctls/posix_ioctl_i2c.h"
#include "trace.h"
#include <stdbool.h>
#include <string.h>

#define QMA_I2C_PATH        "/dev/i2c0"
#define QMA_ADDR_LOW        0x12u
#define QMA_ADDR_HIGH       0x13u
#define QMA_CHIP_ID         0x90u

#define QMA_REG_CHIP_ID     0x00u
#define QMA_REG_DATA        0x01u
#define QMA_REG_RANGE       0x0Fu
#define QMA_REG_BW          0x10u
#define QMA_REG_PM          0x11u
#define QMA_REG_RESET       0x36u
#define QMA_RESET_CMD       0xB6u
#define QMA_PM_ACTIVE       0x80u

#define QMA_MCLK_51K2       0x04u

/* 0x10 BW<4:0> is the ODR selector directly (QST reference driver). */
#define QMA_ODR_100         0x00u
#define QMA_ODR_200         0x01u
#define QMA_ODR_400         0x02u
#define QMA_ODR_800         0x03u
#define QMA_ODR_1600        0x04u
#define QMA_ODR_50          0x05u
#define QMA_ODR_25          0x06u
#define QMA_ODR_12_5        0x07u

#define MAX_QMA_FILES       2

typedef struct
{
    uint8_t i2c_addr;
    bool    probed;
} qma_drv_t;

typedef struct
{
    qma_drv_t              *drv;
    posix_gsensor_config_t  cfg;
    posix_fd_t              i2c_fd;
    int32_t                 lsb_per_g;
    int32_t                 gain_x_den;   /* 256 - GAIN_X */
    int32_t                 gain_y_den;   /* 256 - GAIN_Y */
    int32_t                 gain_z_den;   /* 512 - GAIN_Z */
} qma_file_t;

static qma_drv_t   s_qma_drv = { .i2c_addr = QMA_ADDR_LOW, .probed = false };
static qma_file_t  s_qma_files[MAX_QMA_FILES];
static int         s_qma_file_used[MAX_QMA_FILES];

static int qma_write_reg(qma_file_t *file, uint8_t reg, uint8_t val)
{
    posix_i2c_msg_t m = {
        .addr = file->drv->i2c_addr, .reg = reg, .reg_len = 1u,
        .buf = &val, .len = 1u,
    };
    return posix_ioctl(file->i2c_fd, POSIX_I2C_IOCTL_WRITE_REG, &m);
}

static int qma_read_regs(qma_file_t *file, uint8_t reg, uint8_t *buf, size_t len)
{
    posix_i2c_msg_t m = {
        .addr = file->drv->i2c_addr, .reg = reg, .reg_len = 1u,
        .buf = buf, .len = (uint16_t)len,
    };
    return posix_ioctl(file->i2c_fd, POSIX_I2C_IOCTL_READ_REG, &m);
}

static bool qma_probe(qma_file_t *file)
{
    qma_drv_t *drv = file->drv;
    const uint8_t addrs[2] = { QMA_ADDR_LOW, QMA_ADDR_HIGH };

    for (uint8_t i = 0; i < 2u; i++)
    {
        uint8_t id = 0;
        drv->i2c_addr = addrs[i];
        if (qma_read_regs(file, QMA_REG_CHIP_ID, &id, 1u) == POSIX_OK &&
            id == QMA_CHIP_ID)
        {
            drv->probed = true;
            return true;
        }
    }
    drv->i2c_addr = QMA_ADDR_LOW;
    drv->probed   = false;
    return false;
}

static uint8_t qma_range_code(uint8_t range)
{
    switch (range)
    {
    case POSIX_GSENSOR_RANGE_4G:  return 0x02u;
    case POSIX_GSENSOR_RANGE_8G:  return 0x04u;
    case POSIX_GSENSOR_RANGE_16G: return 0x08u;
    case POSIX_GSENSOR_RANGE_2G:
    default:                      return 0x01u;
    }
}

static int32_t qma_lsb_per_g(uint8_t range)
{
    switch (range)
    {
    case POSIX_GSENSOR_RANGE_4G:  return 2048;
    case POSIX_GSENSOR_RANGE_8G:  return 1024;
    case POSIX_GSENSOR_RANGE_16G: return 512;
    case POSIX_GSENSOR_RANGE_2G:
    default:                      return 4096;
    }
}

static uint8_t qma_odr_code(uint8_t odr_hz)
{
    if (odr_hz >= 1600u)      { return QMA_ODR_1600; }
    else if (odr_hz >= 800u)  { return QMA_ODR_800; }
    else if (odr_hz >= 400u)  { return QMA_ODR_400; }
    else if (odr_hz >= 200u)  { return QMA_ODR_200; }
    else if (odr_hz >= 100u)  { return QMA_ODR_100; }
    else if (odr_hz >= 50u)   { return QMA_ODR_50; }
    else if (odr_hz >= 25u)   { return QMA_ODR_25; }
    else                      { return QMA_ODR_12_5; }
}

static int qma_apply_config(qma_file_t *file)
{
    int rc;

    /* FSR and BW are written in standby, then the part is put back in active. */
    if ((rc = qma_write_reg(file, QMA_REG_PM, 0x00u)) != POSIX_OK) { return rc; }
    if ((rc = qma_write_reg(file, QMA_REG_RANGE, qma_range_code(file->cfg.range))) != POSIX_OK) { return rc; }
    if ((rc = qma_write_reg(file, QMA_REG_BW, qma_odr_code(file->cfg.odr_hz))) != POSIX_OK) { return rc; }
    if ((rc = qma_write_reg(file, QMA_REG_PM, (uint8_t)(QMA_PM_ACTIVE | QMA_MCLK_51K2))) != POSIX_OK) { return rc; }

    file->lsb_per_g = qma_lsb_per_g(file->cfg.range);
    return POSIX_OK;
}

static void qma_reset_and_init(qma_file_t *file)
{
    (void)qma_write_reg(file, QMA_REG_RESET, QMA_RESET_CMD);
    posix_port_delay_ms(5);
    (void)qma_write_reg(file, QMA_REG_RESET, 0x00u);
    posix_port_delay_ms(10);

    /* Wait until the OTP/NVM image load reports done (0x33 bit0 and bit2). */
    for (int i = 0; i < 100; i++)
    {
        uint8_t v = 0;
        if (qma_read_regs(file, 0x33u, &v, 1u) == POSIX_OK &&
            (v & 0x01u) != 0u && (v & 0x04u) != 0u)
        {
            break;
        }
        posix_port_delay_ms(2);
    }

    /* QST reference bring-up sequence. */
    (void)qma_write_reg(file, QMA_REG_PM, 0x80u);
    (void)qma_write_reg(file, QMA_REG_PM, 0x84u);
    (void)qma_write_reg(file, 0x4Au, 0x20u);
    (void)qma_write_reg(file, 0x56u, 0x01u);
    (void)qma_write_reg(file, 0x5Fu, 0x80u);
    posix_port_delay_ms(2);
    (void)qma_write_reg(file, 0x5Fu, 0x00u);
    posix_port_delay_ms(10);
}

static void qma_load_trim(qma_file_t *file)
{
    uint8_t r37 = 0, gx = 0, gy = 0, gz = 0;

    file->gain_x_den = 256;
    file->gain_y_den = 256;
    file->gain_z_den = 512;

    if (qma_read_regs(file, 0x37u, &r37, 1u) != POSIX_OK ||
        qma_read_regs(file, 0x3Bu, &gx, 1u) != POSIX_OK ||
        qma_read_regs(file, 0x3Cu, &gy, 1u) != POSIX_OK ||
        qma_read_regs(file, 0x3Du, &gz, 1u) != POSIX_OK)
    {
        return;
    }

    /* 0x37 bits 4:3 hold GAIN_Z<9:8>; X/Y trims are 8-bit. */
    const int32_t gain_z = (int32_t)gz | (((int32_t)((r37 >> 3) & 0x03u)) << 8);
    const int32_t dx = 256 - (int32_t)gx;
    const int32_t dy = 256 - (int32_t)gy;
    const int32_t dz = 512 - gain_z;

    file->gain_x_den = dx > 64 ? dx : 64;
    file->gain_y_den = dy > 64 ? dy : 64;
    file->gain_z_den = dz > 64 ? dz : 64;
    DBG_DIRECT("qma trim: gx=%02x gy=%02x gz=%03x den=%d/%d/%d",
               (unsigned)gx, (unsigned)gy, (unsigned)gain_z,
               (int)file->gain_x_den, (int)file->gain_y_den, (int)file->gain_z_den);
}

static void *qma_open(void *d, const char *path)
{
    (void)d;
    (void)path;
    qma_file_t *f = NULL;

    for (int i = 0; i < MAX_QMA_FILES; i++)
    {
        if (!s_qma_file_used[i])
        {
            s_qma_file_used[i] = 1;
            f = &s_qma_files[i];
            break;
        }
    }
    if (!f) { return POSIX_OPEN_ERR; }

    memset(f, 0, sizeof(*f));
    f->drv = &s_qma_drv;
    f->cfg.range     = POSIX_GSENSOR_RANGE_2G;
    f->cfg.odr_hz    = 25;
    f->cfg.low_power = 0;
    f->cfg.use_irq   = 0;
    f->i2c_fd        = POSIX_FD_NULL;

    f->i2c_fd = posix_open(QMA_I2C_PATH);
    if (f->i2c_fd == POSIX_FD_NULL)
    {
        s_qma_file_used[f - s_qma_files] = 0;
        return POSIX_OPEN_ERR;
    }

    posix_i2c_config_t bus_cfg = {
        .speed_hz  = POSIX_I2C_SPEED_FAST,
        .addr_bits = POSIX_I2C_ADDR_7BIT,
    };
    (void)posix_ioctl(f->i2c_fd, POSIX_I2C_IOCTL_SET_CONFIG, &bus_cfg);

    if (!f->drv->probed && !qma_probe(f))
    {
        posix_close(f->i2c_fd);
        f->i2c_fd = POSIX_FD_NULL;
        s_qma_file_used[f - s_qma_files] = 0;
        return POSIX_OPEN_ERR;
    }

    qma_reset_and_init(f);
    qma_load_trim(f);
    (void)qma_apply_config(f);
    return f;
}

static int qma_close(void *d, void *fv)
{
    (void)d;
    qma_file_t *f = (qma_file_t *)fv;
    if (!f) { return POSIX_OK; }

    if (f->i2c_fd != POSIX_FD_NULL)
    {
        (void)qma_write_reg(f, QMA_REG_PM, 0x00u);   /* standby */
        posix_close(f->i2c_fd);
        f->i2c_fd = POSIX_FD_NULL;
    }

    int idx = f - s_qma_files;
    if (idx >= 0 && idx < MAX_QMA_FILES) { s_qma_file_used[idx] = 0; }
    return POSIX_OK;
}

static posix_ssize_t qma_read(void *d, void *fv, void *buf, size_t count)
{
    (void)d;
    qma_file_t *file = (qma_file_t *)fv;
    uint8_t raw[6];

    if (count < sizeof(posix_gsensor_axis_t)) { return POSIX_ERR_INVAL; }
    if (qma_read_regs(file, QMA_REG_DATA, raw, sizeof(raw)) != POSIX_OK)
    {
        return POSIX_ERR_IO;
    }

    int32_t rx = (int16_t)(((uint16_t)raw[1] << 8) | raw[0]) >> 2;
    int32_t ry = (int16_t)(((uint16_t)raw[3] << 8) | raw[2]) >> 2;
    int32_t rz = (int16_t)(((uint16_t)raw[5] << 8) | raw[4]) >> 2;

    if (file->gain_x_den > 0) { rx = rx * 256 / file->gain_x_den; }
    if (file->gain_y_den > 0) { ry = ry * 256 / file->gain_y_den; }
    if (file->gain_z_den > 0) { rz = rz * 512 / file->gain_z_den; }

    const int32_t lpg = file->lsb_per_g > 0 ? file->lsb_per_g : 4096;

    posix_gsensor_axis_t *axis = (posix_gsensor_axis_t *)buf;
    axis->x = rx * 1000 / lpg;
    axis->y = ry * 1000 / lpg;
    axis->z = rz * 1000 / lpg;
    return (posix_ssize_t)sizeof(posix_gsensor_axis_t);
}

static posix_ssize_t qma_write(void *d, void *f, const void *b, size_t c)
{
    (void)d; (void)f; (void)b; (void)c;
    return POSIX_ERR_NOSUPP;
}

static int qma_ioctl(void *d, void *fv, unsigned long cmd, void *arg)
{
    (void)d;
    qma_file_t *file = (qma_file_t *)fv;

    switch (cmd)
    {
    case POSIX_GSENSOR_IOCTL_SET_CONFIG:
        if (!arg) { return POSIX_ERR_INVAL; }
        file->cfg = *(posix_gsensor_config_t *)arg;
        return qma_apply_config(file);

    case POSIX_GSENSOR_IOCTL_GET_CONFIG:
        if (!arg) { return POSIX_ERR_INVAL; }
        *(posix_gsensor_config_t *)arg = file->cfg;
        return POSIX_OK;

    case POSIX_GSENSOR_IOCTL_SET_POWER:
        if (!arg) { return POSIX_ERR_INVAL; }
        if (*(int *)arg)
        {
            return qma_apply_config(file);
        }
        return qma_write_reg(file, QMA_REG_PM, 0x00u);

    case POSIX_GSENSOR_IOCTL_SELF_TEST:
        {
            uint8_t id = 0;
            if (qma_read_regs(file, QMA_REG_CHIP_ID, &id, 1u) != POSIX_OK)
            {
                return POSIX_ERR_IO;
            }
            return (id == QMA_CHIP_ID) ? POSIX_OK : POSIX_ERR_IO;
        }

    case POSIX_GSENSOR_IOCTL_READ_FIFO:
        return POSIX_ERR_NOSUPP;

    case POSIX_GSENSOR_IOCTL_READ_TEMP:
    default:
        return POSIX_ERR_NOSUPP;
    }
}

static const posix_driver_ops_t g_qma_ops =
{
    .open  = qma_open,
    .close = qma_close,
    .read  = qma_read,
    .write = qma_write,
    .ioctl = qma_ioctl,
};

static int qma_init(void)
{
    return posix_device_register("/dev/qma6100p", &g_qma_ops, &s_qma_drv);
}
POSIX_INIT_DEVICE_EXPORT(qma_init);
