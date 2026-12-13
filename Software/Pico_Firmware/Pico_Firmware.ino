#include <Wire.h>
#include "FastIMU.h"
#include "Madgwick.h"
#include <QMC5883LCompass.h>

// Hardware configuration
#define IMU_ADDRESS       0x69
#define QMC5883L_ADDRESS  0x0D

// Loop timing for low-latency VR orientation tracking
static const uint32_t IMU_PERIOD_US = 2000;   // 500 Hz IMU and filter loop target
static const uint32_t MAG_PERIOD_US = 10000;  // 100 Hz magnetometer polling (QMC5883L max 200 Hz)

// Madgwick filter gain tuning reference
static const float MADGWICK_BETA = 0.06f;

// Optional calibration and debug output flags
//#define ENABLE_STARTUP_ACC_GYRO_CAL
//#define PRINT_RAW_MAG_FOR_CAL

LSM6DS3 IMU;
QMC5883LCompass mag;
Madgwick filter;

calData imuCal = { 0 };
AccelData IMUAccel;
GyroData IMUGyro;

// Hard-iron bias and soft-iron scale parameters for the magnetometer
struct MagCalibration {
  float biasX;
  float biasY;
  float biasZ;
  float scaleX;
  float scaleY;
  float scaleZ;
};

MagCalibration magCal = {
  0.0f, 0.0f, 0.0f,
  1.0f, 1.0f, 1.0f
};

float lastMagX = 0.0f;
float lastMagY = 0.0f;
float lastMagZ = 0.0f;
bool hasMagSample = false;

// Apply axis alignment (if needed) and calibration offsets/scales to magnetometer readings
static inline void readCalibratedMag(float &mx, float &my, float &mz) {
  mag.read();
  int rawX = mag.getX();
  int rawY = mag.getY();
  int rawZ = mag.getZ();

  #ifdef PRINT_RAW_MAG_FOR_CAL
  Serial.print("MAG_RAW,");
  Serial.print(rawX); Serial.print(",");
  Serial.print(rawY); Serial.print(",");
  Serial.println(rawZ);
  #endif

  mx = ((float)rawX - magCal.biasX) * magCal.scaleX;
  my = ((float)rawY - magCal.biasY) * magCal.scaleY;
  mz = ((float)rawZ - magCal.biasZ) * magCal.scaleZ;
}

void setup() {
  Wire.begin();
  Wire.setClock(400000);

  // Avoid blocking boot when running standalone without a host serial monitor
  Serial.begin(921600);

  int err = IMU.init(imuCal, IMU_ADDRESS);
  if (err != 0) {
    while (true) {
      Serial.print("IMU_INIT_ERR,");
      Serial.println(err);
      delay(500);
    }
  }

mag.setADDR(QMC5883L_ADDRESS);
mag.init();
mag.setMode(0x01, 0x0C, 0x00, 0x00);

  #ifdef ENABLE_STARTUP_ACC_GYRO_CAL
  delay(2000);
  IMU.calibrateAccelGyro(&imuCal);
  err = IMU.init(imuCal, IMU_ADDRESS);
  if (err != 0) {
    while (true) {
      Serial.print("IMU_REINIT_ERR,");
      Serial.println(err);
      delay(500);
    }
  }
  #endif

  float sampleFreqHz = 1000000.0f / (float)IMU_PERIOD_US;
  filter.begin(sampleFreqHz);
  (void)MADGWICK_BETA;
}

void loop() {
  static uint32_t lastImuTick = micros();
  static uint32_t lastMagTick = micros();
  static uint32_t lastAccelTs = 0;
  static uint32_t lastGyroTs  = 0;

  uint32_t now = micros();

  if ((uint32_t)(now - lastMagTick) >= MAG_PERIOD_US) {
    lastMagTick = now;
    float mx, my, mz;
    readCalibratedMag(mx, my, mz);
    lastMagX = mx;
    lastMagY = my;
    lastMagZ = mz;
    hasMagSample = true;
  }

  if ((uint32_t)(now - lastImuTick) >= IMU_PERIOD_US) {
    lastImuTick = now;

    IMU.update();
    IMU.getAccel(&IMUAccel);
    IMU.getGyro(&IMUGyro);

    bool newAccel = (IMUAccel.timestamp != lastAccelTs);
    bool newGyro  = (IMUGyro.timestamp  != lastGyroTs);

    if (newAccel && newGyro) {
      lastAccelTs = IMUAccel.timestamp;
      lastGyroTs  = IMUGyro.timestamp;

      if (hasMagSample) {
        filter.update(
          IMUGyro.gyroX, IMUGyro.gyroY, IMUGyro.gyroZ,
          IMUAccel.accelX, IMUAccel.accelY, IMUAccel.accelZ,
          lastMagX, lastMagY, lastMagZ
        );
      } else {
        filter.updateIMU(
          IMUGyro.gyroX, IMUGyro.gyroY, IMUGyro.gyroZ,
          IMUAccel.accelX, IMUAccel.accelY, IMUAccel.accelZ
        );
      }
    }

    // Stream orientation quaternion (w,x,y,z) over serial
    Serial.print(filter.getQuatW(), 4);
    Serial.print(',');
    Serial.print(filter.getQuatX(), 4);
    Serial.print(',');
    Serial.print(filter.getQuatY(), 4);
    Serial.print(',');
    Serial.println(filter.getQuatZ(), 4);
  }
}
