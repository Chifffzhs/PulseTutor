# Архітектура прошивки

```text
Core (HAL init, .ioc)
  └── Platform (GPIO, ADC, USART, clock and I²C)
        ├── App (filtering, release-independent input logic)
        │     └── Devices (MPU registers and sample units)
        └── Devices via PtImuBus callbacks
```

Core налаштовує GPIO, ADC1, I2C1 та USART2 і передає дескриптори платформі. Визначення контактів беруться з firmware.ioc та ініціалізації GPIO. Адаптер програмного I²C перемикає лише PB8/PB9, використовує відкритий стік і обмежує очікування підняття SCL. HAL/CMSIS залишаються у Drivers; драйвер MPU отримує тільки read/write з операційним статусом. Під час тесту на хості ці дві операції замінює модель регістрів.

Для PB0 фільтр утримує кандидата 12 мс. Для коду ADC береться медіана п’яти, для трьох осей — покомпонентна медіана трьох. Прикладний шар знає тільки про часові мітки, коди та mg. Окремо ведуться кількість запланованих запусків, пропуски, відмови й відкинуті UART-рядки. Команда make check-layers перевіряє залежності заголовків. make test і make sanitize запускають ті самі тести без плати.

## Версії

STM32CubeC0 1.0.1, Cortex-M0+ CMSIS та HAL з SP-Boilerplate. Відсутні в початковому проєкті модулі ADC/ADCEx і LL ADC отримано з STM32C0xx HAL 1.0.1, ревізія 24999b605d0b9da3e4675c4c884036ae724bb59f. Ліцензії збережено під firmware/Drivers. Тести не потребують стороннього фреймворку. Wokwi Custom Chips API використано для відтворюваних тестових входів; заголовок отримано з https://wokwi.com/api/chips/wokwi-api.h, компілятор — WASI SDK 24.
