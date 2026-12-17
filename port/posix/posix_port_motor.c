/*
 * POSIX motor device (/dev/motor0) for the C18 wristband.
 *
 * The board has a brushed vibration motor driven by P3_5 (MOT_EN) with
 * TIM2 PWM.  The PWM hardware is owned by /dev/pwm0; this driver is the
 * policy layer: it maps a 0..100 % strength to the C18 five-level duty
 * table, bounds pulse durations and stops the motor automatically.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <trace.h>
#include <os_timer.h>

#include "posix.h"
#include "ioctls/posix_ioctl_motor.h"
#include "ioctls/posix_ioctl_pwm.h"

#include "posix_port_internal.h"

#define MOTOR_DEV_PATH      "/dev/motor0"
#define MOTOR_PWM_PATH      "/dev/pwm0"
#define MOTOR_PWM_HZ        1000u
#define MOTOR_LEVEL_MIN     1u
#define MOTOR_LEVEL_MAX     5u
#define MOTOR_MAX_STRENGTH  100u
#define MOTOR_MAX_PULSE_MS  1000u
#define MOTOR_TIMER_ID      2u

static posix_fd_t s_pwm_fd = POSIX_FD_NULL;
static void      *s_stop_timer;
static bool       s_open;
static bool       s_running;
static uint8_t    s_strength;
static char       s_priv;
static bool       s_registered;

static uint8_t motor_level_from_strength(uint8_t strength)
{
    if (strength == 0u)
    {
        return 0u;
    }
    if (strength <= 20u)
    {
        return 5u;
    }
    if (strength <= 40u)
    {
        return 4u;
    }
    if (strength <= 60u)
    {
        return 3u;
    }
    if (strength <= 80u)
    {
        return 2u;
    }
    return 1u;
}

static int motor_apply(uint8_t strength)
{
    if (s_pwm_fd == POSIX_FD_NULL)
    {
        return POSIX_ERR_NODEV;
    }
    if (strength > MOTOR_MAX_STRENGTH)
    {
        strength = MOTOR_MAX_STRENGTH;
    }

    uint8_t level = motor_level_from_strength(strength);
    if (level == 0u)
    {
        if (s_running)
        {
            DBG_DIRECT("motor: off");
        }
        s_running = false;
        s_strength = 0u;
        return posix_ioctl(s_pwm_fd, POSIX_PWM_IOCTL_STOP, NULL);
    }

    if (level < MOTOR_LEVEL_MIN)
    {
        level = MOTOR_LEVEL_MIN;
    }
    if (level > MOTOR_LEVEL_MAX)
    {
        level = MOTOR_LEVEL_MAX;
    }

    posix_pwm_config_t cfg =
    {
        .channel    = 0,
        .freq_hz    = MOTOR_PWM_HZ,
        .duty_cycle = (float)(10u - level) / 10.0f,
        .polarity   = POSIX_PWM_POLARITY_NORMAL,
    };
    int rc = posix_ioctl(s_pwm_fd, POSIX_PWM_IOCTL_SET_CONFIG, &cfg);
    if (rc != POSIX_OK)
    {
        return rc;
    }
    rc = posix_ioctl(s_pwm_fd, POSIX_PWM_IOCTL_START, NULL);
    if (rc != POSIX_OK)
    {
        return rc;
    }

    s_running = true;
    s_strength = strength;
    DBG_DIRECT("motor: on level=%u strength=%u", (unsigned)level, (unsigned)strength);
    return POSIX_OK;
}

static void motor_stop_timer_cb(void *param)
{
    (void)param;
    (void)motor_apply(0u);
}

static bool motor_ensure_timer(void)
{
    if (s_stop_timer != NULL)
    {
        return true;
    }
    return os_timer_create(&s_stop_timer, "motor", MOTOR_TIMER_ID,
                           100u, false, motor_stop_timer_cb);
}

static void motor_cancel_timer(void)
{
    if (s_stop_timer != NULL)
    {
        (void)os_timer_stop(&s_stop_timer);
    }
}

static void *motor_open(void *drv_data, const char *path)
{
    (void)drv_data;
    (void)path;

    if (s_open)
    {
        return POSIX_OPEN_ERR;
    }

    s_pwm_fd = posix_open(MOTOR_PWM_PATH);
    if (s_pwm_fd == POSIX_FD_NULL)
    {
        return POSIX_OPEN_ERR;
    }
    (void)posix_ioctl(s_pwm_fd, POSIX_PWM_IOCTL_STOP, NULL);

    if (!motor_ensure_timer())
    {
        (void)posix_close(s_pwm_fd);
        s_pwm_fd = POSIX_FD_NULL;
        return POSIX_OPEN_ERR;
    }

    s_open = true;
    s_running = false;
    s_strength = 0u;
    return &s_priv;
}

static int motor_close(void *drv_data, void *file_priv)
{
    (void)drv_data;
    (void)file_priv;

    motor_cancel_timer();
    (void)motor_apply(0u);
    if (s_pwm_fd != POSIX_FD_NULL)
    {
        (void)posix_close(s_pwm_fd);
        s_pwm_fd = POSIX_FD_NULL;
    }
    s_open = false;
    return POSIX_OK;
}

static posix_ssize_t motor_read(void *drv_data, void *file_priv,
                                void *buf, size_t count)
{
    (void)drv_data;
    (void)file_priv;
    (void)buf;
    (void)count;
    return POSIX_ERR_NOSUPP;
}

static posix_ssize_t motor_write(void *drv_data, void *file_priv,
                                 const void *buf, size_t count)
{
    (void)drv_data;
    (void)file_priv;
    (void)buf;
    (void)count;
    return POSIX_ERR_NOSUPP;
}

static int motor_ioctl(void *drv_data, void *file_priv,
                       unsigned long cmd, void *arg)
{
    (void)drv_data;
    (void)file_priv;

    switch (cmd)
    {
    case POSIX_MOTOR_IOCTL_START:
        if (arg == NULL)
        {
            return POSIX_ERR_INVAL;
        }
        motor_cancel_timer();
        return motor_apply(*(const uint8_t *)arg);

    case POSIX_MOTOR_IOCTL_STOP:
        motor_cancel_timer();
        return motor_apply(0u);

    case POSIX_MOTOR_IOCTL_PULSE:
        {
            if (arg == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            const posix_motor_pulse_t *pulse = (const posix_motor_pulse_t *)arg;
            uint16_t duration = pulse->duration_ms;
            if (duration == 0u)
            {
                return POSIX_ERR_INVAL;
            }
            if (duration > MOTOR_MAX_PULSE_MS)
            {
                duration = MOTOR_MAX_PULSE_MS;
            }

            motor_cancel_timer();
            int rc = motor_apply(pulse->strength);
            if (rc != POSIX_OK)
            {
                return rc;
            }
            if (!motor_ensure_timer() ||
                !os_timer_restart(&s_stop_timer, duration))
            {
                (void)motor_apply(0u);
                return POSIX_ERR_IO;
            }
            return POSIX_OK;
        }

    case POSIX_MOTOR_IOCTL_SET_STRENGTH:
        if (arg == NULL)
        {
            return POSIX_ERR_INVAL;
        }
        return motor_apply(*(const uint8_t *)arg);

    default:
        return POSIX_ERR_NOSUPP;
    }
}

static const posix_driver_ops_t s_motor_ops =
{
    .open  = motor_open,
    .close = motor_close,
    .read  = motor_read,
    .write = motor_write,
    .ioctl = motor_ioctl,
};

void posix_port_motor_init(void)
{
    if (s_registered)
    {
        return;
    }
    if (posix_device_register(MOTOR_DEV_PATH, &s_motor_ops, &s_priv) != POSIX_OK)
    {
        APP_PRINT_ERROR0("posix: motor device register failed");
        return;
    }
    s_registered = true;
}
