#pragma once
struct Servo { void setPeriodHertz(int); int attach(int, int, int); void write(float); };
