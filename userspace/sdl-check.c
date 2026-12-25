// SPDX-License-Identifier: GPL-2.0-only
/* Inspect a virtual Edge through the system SDL, without opening other pads. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
	if (!SDL_Init(SDL_INIT_GAMEPAD)) {
		fprintf(stderr, "SDL init: %s\n", SDL_GetError());
		return 1;
	}
	SDL_Gamepad *pad = NULL;
	int count = 0;
	SDL_JoystickID *ids = SDL_GetGamepads(&count);
	for (int i = 0; i < count; i++) {
		if (SDL_GetGamepadVendorForID(ids[i]) == 0x054c &&
		    SDL_GetGamepadProductForID(ids[i]) == 0x0df2) {
			pad = SDL_OpenGamepad(ids[i]);
			break;
		}
	}
	SDL_free(ids);
	if (!pad) {
		fprintf(stderr, "No virtual Edge available. %s\n", SDL_GetError());
		SDL_Quit();
		return 1;
	}
	bool gyro = SDL_SetGamepadSensorEnabled(pad, SDL_SENSOR_GYRO, true);
	bool accel = SDL_SetGamepadSensorEnabled(pad, SDL_SENSOR_ACCEL, true);
	unsigned int paddles = 0, pressed = 0;
	for (int i = 0; i < 4; i++)
		if (SDL_GamepadHasButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1 + i))
			paddles |= 1u << i;
	printf("SDL %d: %s, gyro %d, accel %d, paddle mask %#x\n", SDL_GetVersion(),
	       SDL_GetGamepadName(pad), gyro, accel, paddles);
	printf("Mapping: ");
	char *mapping = SDL_GetGamepadMapping(pad);
	puts(mapping ? mapping : "(none)");
	SDL_free(mapping);
	unsigned int samples = 0, acceleration = 0;
	float peak = 0;
	int travel = 0;
	Uint64 end = SDL_GetTicks() + 8000;
	while (SDL_GetTicks() < end && SDL_GamepadConnected(pad)) {
		SDL_Event e;
		while (SDL_PollEvent(&e)) {
			if (e.type == SDL_EVENT_GAMEPAD_SENSOR_UPDATE &&
			    e.gsensor.which == SDL_GetGamepadID(pad)) {
				if (e.gsensor.sensor == SDL_SENSOR_GYRO) {
					samples++;
					for (int j = 0; j < 3; j++) {
						float x = SDL_fabsf(e.gsensor.data[j]);
						if (x > peak)
							peak = x;
					}
				} else if (e.gsensor.sensor == SDL_SENSOR_ACCEL) {
					acceleration++;
				}
			}
		}
		for (int i = 0; i < 4; i++) {
			if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1 + i))
				pressed |= 1u << i;
			int val = SDL_abs(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX + i));
			if (val > travel)
				travel = val;
		}
		SDL_Delay(2);
	}
	printf("Gyro events %u, peak %.3f rad/s, accelerometer events %u, stick peak %d, paddles pressed %#x\n",
	       samples, peak, acceleration, travel, pressed);
	SDL_CloseGamepad(pad);
	SDL_Quit();
	return !(gyro && accel && samples && acceleration && paddles == 15);
}
