# Захоплення ЛР2

ELF SHA-256: a99a41f74ccadcfdda865d24fa1595a7bdd2394255fcce16cb5eb842264efd81.

- lab2-native.vcd — Nucleo-C031C6 з MPU-6050 і потенціометром штатних моделей Wokwi 4.1.0. WHO_AM_I, wake, range, burst; команди NACK і PROBE в активному потоці.
- lab2-stimulus.vcd — той самий ELF; C-фікстура подає три положення ADC, брязкіт і три натискання. Від 2,150 до 2,650 с пристрій відхиляє звернення I²C.
- lab2-i2c-start.txt — анотації декодера I²C для перших 45 мс native VCD. ID: 68. Перший пакет 3B: 00 00 00 00 40 00, тобто (0,0,1000) mg.
- lab2-native.uart і lab2-stimulus.uart — незалежний запис USART2 через RFC2217, 115200 8N1.

VCD записує зміни станів із часовою базою 1 нс, без тригера. Для імпорту в sigrok-cli використано vcd:downsample=100 (100 нс на відлік). Канали: D0 LD4, D1 SCL, D2 SDA, D3 TX, D4 TAP, D5 ADC_STROBE, D6 TAP_ACCEPT, D7 FAULT у фікстурі. Для аналізу розподілів запустити tools/analyze-lab2.py з шляхом до VCD.
