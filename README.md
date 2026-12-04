# PulseTutor

Колодницький Ярослав Андрійович, ІО-36.

Настільний тренажер ритму на Nucleo-C031C6. Світлодіод задає відлік, кнопка реєструє удари, потенціометр задає темп, а MPU-6050 допомагає виявляти рух основи.

- [Вимоги та критерії перевірки](docs/PRD.md)
- [Компоненти й призначення контактів](docs/hardware-components.md)

Для ЛР2 виконайте `make build` з кореня проєкту. Відкрийте цю папку у VS Code й виконайте **Wokwi: Start Simulator**. У терміналі з’являться `SELF` і періодичні рядки `S` з ADC, BPM, прискоренням та лічильниками. Команди `PROBE` і `NACK` повторюють перевірку ID і навмисне звернення за відсутньою адресою. Після **Wokwi: Stop Simulator** запис сигналів доступний у `firmware/build/wokwi.vcd`.

- [Підключення стенда](docs/pinout.md)
- [Архітектура і версії залежностей](docs/architecture.md)
- [Записи ЛР2](docs/captures/README.md)
- `make test sanitize` — тести на хості з перевіркою залежностей шарів.
- `python3 tests/stimulus/prepare.py --clang /шлях/до/wasi-sdk/bin/clang` — зібрати стенд із відтворюваними сигналами. Для запуску вибрати `firmware/build/sensor-stimulus/wokwi.toml` через **Wokwi: Select Config File**.
- [Лабораторна робота 3](docs/lab3/report.pdf) · [результати](docs/lab3-report.md) · [прошивка](docs/lab3/measured/firmware.elf)
- [Лабораторна робота 4](docs/lab4/report.pdf) · [результати](docs/lab4-report.md) · [прошивка](docs/lab4/measured/firmware.elf)
- [Лабораторна робота 5](docs/lab5/report.pdf) · [результати](docs/lab5-report.md) · [прошивка](docs/lab5/measured/firmware.elf)
