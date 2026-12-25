//
// Created by wangm on 2026/12/9.
//

#include "../Inc/drv_mpu6050.h"

#include <math.h>
#include <string.h>

#define TIMEOUT 0x20
#define RAD_TO_DEG 57.2957795f

/* 当前模块 WHO_AM_I = 0x70，是 MPU6500 兼容片；加速度/陀螺量程与 MPU6050 相同。 */
#define MPU_ACCEL_LSB_PER_G 16384.0f
#define MPU_GYRO_LSB_PER_DPS 131.0f
#define MPU_TEMP_LSB_PER_C 333.87f
#define MPU_TEMP_OFFSET_C 21.0f

static void DRV_Mpu6050_Convert(DRV_Mpu6050* this) {
    this->ax_g = (float) this->ax / MPU_ACCEL_LSB_PER_G;
    this->ay_g = (float) this->ay / MPU_ACCEL_LSB_PER_G;
    this->az_g = (float) this->az / MPU_ACCEL_LSB_PER_G;

    this->gx_dps = (float) this->gx / MPU_GYRO_LSB_PER_DPS;
    this->gy_dps = (float) this->gy / MPU_GYRO_LSB_PER_DPS;
    this->gz_dps = (float) this->gz / MPU_GYRO_LSB_PER_DPS;

    this->temp_c = (float) this->temp_raw / MPU_TEMP_LSB_PER_C + MPU_TEMP_OFFSET_C;
}

static bool DRV_Mpu6050_ReadData(DRV_Mpu6050* this) {
    uint8_t buf[14];
    HAL_StatusTypeDef st = DRV_Mpu6050_Read(this, 0x3B, buf, sizeof(buf));
    this->last_status = st;
    if (st != HAL_OK) { return false; }

    this->ax = (int16_t) (((uint16_t) buf[0] << 8) | buf[1]);
    this->ay = (int16_t) (((uint16_t) buf[2] << 8) | buf[3]);
    this->az = (int16_t) (((uint16_t) buf[4] << 8) | buf[5]);
    this->temp_raw = (int16_t) (((uint16_t) buf[6] << 8) | buf[7]);
    this->gx = (int16_t) (((uint16_t) buf[8] << 8) | buf[9]);
    this->gy = (int16_t) (((uint16_t) buf[10] << 8) | buf[11]);
    this->gz = (int16_t) (((uint16_t) buf[12] << 8) | buf[13]);
    return true;
}

HAL_StatusTypeDef DRV_Mpu6050_Init(DRV_Mpu6050* this, I2C_HandleTypeDef* hi2c, uint8_t address, uint32_t period) {
    memset(this, 0, sizeof(DRV_Mpu6050));
    this->last_status = HAL_ERROR;

    BSP_I2c* i2c = &this->i2c;
    BSP_I2c_Init(i2c, hi2c, address);
    BSP_Time_Init(&this->timer, period);

    if (this->i2c.hi2c == NULL) { return HAL_ERROR; }

    // 联通测试;
    HAL_StatusTypeDef st = BSP_I2c_IsDeviceReady(i2c, 2, 0x20);
    if (st != HAL_OK) { return st; }

    // 唤醒
    uint8_t awaken = 0x00;
    st = DRV_Mpu6050_Write(this, 0x6B, &awaken, 1);
    if (st != HAL_OK) { return st; }

    HAL_Delay(50);

    // config: 陀螺 DLPF 41Hz  降噪
    // ACCEL_config  ±2 g
    // GYRO_config  ±250°/s
    // ACCEL_CONFIG2 加速度 DLPF 41Hz（MPU6500 的加速度滤波在这里）
    uint8_t add[] = {0x1A, 0x1C, 0x1B, 0x1D};
    uint8_t val[] = {0x03, 0x00, 0x00, 0x03};
    for (int i = 0; i < 4; ++i) {
        st = DRV_Mpu6050_Write(this, add[i], &val[i], 1);
        if (st != HAL_OK) { return st; }
    }
    this->last_status = HAL_OK;
    return HAL_OK;
}

HAL_StatusTypeDef DRV_Mpu6050_Write(DRV_Mpu6050* this, uint8_t mem_address, uint8_t* data, uint16_t size) {
    return BSP_I2c_MemWrite(&this->i2c, mem_address, I2C_MEMADD_SIZE_8BIT, data, size, TIMEOUT);
}

HAL_StatusTypeDef DRV_Mpu6050_Read(DRV_Mpu6050* this, uint8_t mem_address, uint8_t* data, uint16_t size) {
    return BSP_I2c_MemRead(&this->i2c, mem_address, I2C_MEMADD_SIZE_8BIT, data, size, TIMEOUT);
}

void DRV_Mpu6050_Update(DRV_Mpu6050* this) {
    if (!BSP_Time_PeriodControl(&this->timer)) { return; }
    if (!DRV_Mpu6050_ReadData(this)) { return; }
    DRV_Mpu6050_Convert(this);
    this->pitch_deg = 0;
    this->roll_deg = 0;
}

float DRV_Mpu6050_GetPitchDeg(DRV_Mpu6050* this) {
    if (this->pitch_deg == 0) {
        this->pitch_deg = atan2f(-this->ax_g, sqrtf(this->ay_g * this->ay_g + this->az_g * this->az_g)) * RAD_TO_DEG;
    }
    return this->pitch_deg;
}

float DRV_Mpu6050_GetRollDeg(DRV_Mpu6050* this) {
    if (this->roll_deg == 0) {
        this->roll_deg = atan2f(this->ay_g, this->az_g) * RAD_TO_DEG;
    }
    return this->roll_deg;
}
