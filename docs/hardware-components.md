# Компоненти PulseTutor

Спільне живлення 3,3 В, спільна земля. У Nucleo-C031C6 виводи PA2/PA3 зарезервовано для USART2, PA5 — для LD4. Розведення використовує призначення LQFP48 у [DS13867](https://www.st.com/resource/en/datasheet/stm32c031g6.pdf), таблиці 11–13, с. 30–37, і таблицю призначення виводів [UM2953](https://www.st.com/resource/en/user_manual/um2953-stm32c0-nucleo64-board-mb1717-stmicroelectronics.pdf).

| Компонент | Підключення | Живлення та дані | Джерело |
| --- | --- | --- | --- |
| B3F-1000 | Кнопка між 3,3 В і PB0, зовнішній pull-down 1,5 кОм | Близько 2,2 мА через замкнений контакт, у спокої ланцюг розімкнений. Активний високий рівень. Брязкіт усувається програмно. | [OMRON B3F](https://omronfs.omron.com/en_US/ecb/products/pdf/en-b3f.pdf#page=3), с. 3, електричні характеристики |
| PTV09, 10 кОм linear | Крайні контакти на 3,3 В та GND, повзунок на PA0 / ADC1_IN0 | Номінально 0,33 мА та 1,09 мВт. Код ADC 0–4095, напруга приблизно 0–3,3 В. | [Bourns PTV09](https://www.bourns.com/docs/product-datasheets/PTV09.pdf#page=1), с. 1, електричні характеристики |
| MPU-6050 | VCC 3,3 В, GND спільний, AD0 = 0. PB8 (SCL) і PB9 (SDA) в AF6 з підтяжками 4,7 кОм до 3,3 В | VDD 2,375–3,46 В, типовий струм 3,9 мА при активних акселерометрі й гіроскопі. Адреса 0x68, I²C Standard-mode, допустимо до 400 кГц. | [TDK PS-MPU-6000A-00, rev. 3.4](https://product.tdk.com/system/files/dam/doc/product/sensor/mortion-inertial/imu/data_sheet/mpu-6000-datasheet1.pdf), с. 13–16, 20, 35–36 |
| LD4 | PA5, вихід push-pull, активний високий рівень | Бортовий LED, використовується для відліку й ритмічних підказок. | [UM2953](https://www.st.com/resource/en/user_manual/um2953-stm32c0-nucleo64-board-mb1717-stmicroelectronics.pdf), розділи про LED і розведення |
| USART2 | PA2 TX, PA3 RX, AF1; 115200 8N1 | Обмін командами і журналом. У Wokwi під’єднаний до серійного монітора. | DS13867, таблиця 12; UM2953, розділ ST-LINK Virtual COM Port |

## План доступу до регістрів MPU-6050

Документ [RM-MPU-6000A-00, rev. 4.2](https://www.invensense.tdk.com/en-us/search-result?query=6050) визначає `WHO_AM_I` (0x75, очікуване 0x68; §4.32), `PWR_MGMT_1` (0x6B, вихід зі сну; §4.28), `ACCEL_CONFIG` (0x1C, ±2 g; §4.5) та шість байтів `ACCEL_XOUT_H`…`ACCEL_ZOUT_L` (0x3B…0x40; §4.17). У ЛР1 для перевірки фізичної шини достатньо адресного циклу 0x68 і ACK. Перетворення даних заплановано в ЛР2.

Моделі стенда описані в документації Wokwi: [Nucleo](https://docs.wokwi.com/parts/board-st-nucleo-c031c6), [MPU-6050](https://docs.wokwi.com/parts/wokwi-mpu6050), [потенціометр](https://docs.wokwi.com/parts/wokwi-potentiometer), [кнопка](https://docs.wokwi.com/parts/wokwi-pushbutton). Модель потенціометра має цифрове керування положенням і спрощене аналогове живлення.
