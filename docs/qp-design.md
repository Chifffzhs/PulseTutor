# PulseTutor на QP/C

QP/C 8.1.6 (`1a078e8ff21e36ab7c3a2b98a09e43712f18ec9e`) працює через порт GCC ARM_CM0 того самого ядра FreeRTOS 11.1.0, яке використано в ЛР4. Вихідний код QP/C і ліцензії розміщені в `firmware/Middlewares/QPC`. Номінальний тік FreeRTOS 1000 Гц.

| Об’єкт | Пріоритет | Ресурси | Основні події |
| --- | ---: | --- | --- |
| Controller | 5 | Кнопка, ADC, підказки, модель вправи | CONTROL_TICK, COMMAND, SAMPLE, SAVED |
| Console | 4 | UART та складання команд | RX_READY, PRINT, CONSOLE_TICK |
| Sensor | 3 | GPIO I²C та MPU-6050 | SENSOR_TICK, I2C_STEP, SENSOR_PERIOD |
| Storage | 2 | Сторінки Flash, CRC, запис спроби | SAVE, FLASH_STEP, FLASH_POLL |

Controller використовує ієрархію станів Idle та Active з CountIn, Play і Score. Sensor і Storage повертають статус помилки у відповіді на відлік або запис. Console передає байти зі сформованого рядка та відновлює відкладені повідомлення в міру звільнення UART. Запит запису має ідентифікатор спроби. Controller звіряє його з відповіддю перед оновленням історії.

У штатній збірці черги і стеки всіх об’єктів статичні, дані передаються подіями з двох фіксованих пулів. Одноразові часові події вводу й консолі переозброюються під час обробки. Коли обробник затримався, черга не нагромаджує повторні копії того самого тіку. Операції Flash продовжуються через окремі події. У режимі порівняння спільний м’ютекс Sensor і Storage вмикається лише для досліду.

[Схема взаємодії](statecharts/ao-flow.svg), [Controller і Sensor](statecharts/states-controller-sensor.svg), [Storage і Console](statecharts/states-storage-console.svg).
