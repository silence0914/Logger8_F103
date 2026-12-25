//
// Created by wangm on 2026/12/9.
//

#ifndef BUBBLE_F103_DRV_MPU6050_H
#define BUBBLE_F103_DRV_MPU6050_H
#include "bsp_i2c.h"
#include "bsp_time.h"

typedef struct DRV_Mpu6050 {
    BSP_I2c i2c;

    int16_t ax;
    int16_t ay;
    int16_t az;
    int16_t temp_raw;
    int16_t gx;
    int16_t gy;
    int16_t gz;

    float ax_g;
    float ay_g;
    float az_g;
    float gx_dps;
    float gy_dps;
    float gz_dps;
    float temp_c;

    float roll_deg;
    float pitch_deg;

    BSP_Time timer;
    HAL_StatusTypeDef last_status;
} DRV_Mpu6050;

HAL_StatusTypeDef DRV_Mpu6050_Init(DRV_Mpu6050* this, I2C_HandleTypeDef* hi2c, uint8_t address, uint32_t period);
HAL_StatusTypeDef DRV_Mpu6050_Write(DRV_Mpu6050* this, uint8_t mem_address, uint8_t* data, uint16_t size);
HAL_StatusTypeDef DRV_Mpu6050_Read(DRV_Mpu6050* this, uint8_t mem_address, uint8_t* data, uint16_t size);
void DRV_Mpu6050_Update(DRV_Mpu6050* this);
float DRV_Mpu6050_GetPitchDeg(DRV_Mpu6050* this);
float DRV_Mpu6050_GetRollDeg(DRV_Mpu6050* this);
#endif //BUBBLE_F103_DRV_MPU6050_H
