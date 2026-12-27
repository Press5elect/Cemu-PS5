#pragma once
#include "Mahony.h"
#include "MotionSample.h"

// utility class to translate external motion input (DSU, SDL GamePad sensors) into the values expected by VPAD API (and maybe others in the future)
class WiiUMotionHandler
{
public:
	// gyro is in radians/sec
	void processMotionSample(
		float deltaTime,
		float gx, float gy, float gz,
		float accx, float accy, float accz)
	{
		m_gyro[0] = gx;
		m_gyro[1] = gy;
		m_gyro[2] = gz;
		m_prevAcc[0] = m_acc[0];
		m_prevAcc[1] = m_acc[1];
		m_prevAcc[2] = m_acc[2];
		m_acc[0] = accx;
		m_acc[1] = accy;
		m_acc[2] = accz;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		// PS5: the tilt, pointed at the TV and as a Wii Remote held sideways (WiimoteController::ps5_motion's axes)
		m_ps5Tilt[0].Feed(deltaTime, -accx, -accy, accz);
		m_ps5Tilt[1].Feed(deltaTime, -accz, -accy, -accx);
#endif
		// integrate acc and gyro samples into IMU
		m_imu.updateIMU(deltaTime, gx, gy, gz, accx, accy, accz);

		// get orientation from IMU
		m_orientation[0] = _radToOrientation(-m_imu.getYawRadians()) - 0.50f;
		m_orientation[1] = _radToOrientation(-m_imu.getPitchRadians()) - 0.50f;
		m_orientation[2] = _radToOrientation(m_imu.getRollRadians());
	}

	MotionSample getMotionSample()
	{
		float q[4];
		m_imu.getQuaternion(q);
		float gBias[3];
		m_imu.getGyroBias(gBias);
		float gyroDebiased[3];
		gyroDebiased[0] = m_gyro[0] - gBias[0];
		gyroDebiased[1] = m_gyro[1] - gBias[1];
		gyroDebiased[2] = m_gyro[2] - gBias[2];
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		MotionSample sample(m_acc, MotionSample::calculateAccAcceleration(m_prevAcc, m_acc), gyroDebiased, m_orientation, q);
		for (int i = 0; i < 2; ++i)
			sample.ps5_set_tilt(i == 1, m_ps5Tilt[i].Across(), m_ps5Tilt[i].Up());
		return sample;
#else
		return MotionSample(m_acc, MotionSample::calculateAccAcceleration(m_prevAcc, m_acc), gyroDebiased, m_orientation, q);
#endif
	}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	void ps5_learn_when_still() { m_imu.ps5_learn_when_still(); }
#endif
private:

	// VPAD orientation unit is 1.0 = one revolution around the axis
	float _radToOrientation(float rad)
	{
		return rad / (2.0f * 3.14159265f);
	}

	MahonySensorFusion m_imu;
	// state
	float m_gyro[3]{};
	float m_acc[3]{};
	float m_prevAcc[3]{};
	// calculated values
	float m_orientation[3]{};
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	ps5::motion::Tilt m_ps5Tilt[2];
#endif
};