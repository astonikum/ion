# Стандартная библиотека ION

Модули `std` поставляются с CLI. Их можно импортировать в приложении и в локальной библиотеке без записи в `dependencies`.

```ion
import std.io
import std.str

i32 main() {
    string greeting = "Привет, " + "мир"
    io.println(greeting)
    io.println(str.len(greeting))
    return 0
}
```

## Строки

`string` хранит неизменяемый текст в UTF-8. Переменной `mut string` можно присвоить другую строку. Литералы заключаются в двойные кавычки и поддерживают экранирование JSON, включая `\n`, `\"` и `\u0000`. Оператор `+` соединяет строки. Операторы `== != < <= > >=` сравнивают последовательности кодовых точек лексикографически с учётом регистра. Нормализация Unicode автоматически не выполняется.

| Модуль | Функции |
| --- | --- |
| `std.str` | `len(string)` возвращает число кодовых точек типа `u64`. Для `"🌍"` это 1, для `"🇷🇺"` это 2. |
| `std.io` | `print(x)` и `println(x)` выводят строку, число или `bool`. `read_line()` возвращает `result<string>`, убирая завершающий LF или CRLF. |
| `std.math` | `abs(x)`, `min(a, b)`, `max(a, b)` сохраняют числовой тип. `sqrt(x)`, `floor(x)`, `ceil(x)` принимают и возвращают `f32` или `f64`. Для минимального знакового целого `abs` даёт то же значение по правилам целочисленной арифметики ION. |
| `std.fs` | `read_text(path)` возвращает `result<string>`. `write_text(path, text)` создаёт или перезаписывает файл в UTF-8 и возвращает `result<void>`. Переводы строк сохраняются. |

## Результаты и ошибки

```ion
import std.fs
import std.io

result<void> copy_text(string from, string to) {
    string text = try fs.read_text(from)
    try fs.write_text(to, text)
    return ok()
}

i32 main() {
    switch(copy_text("input.txt", "output.txt")) {
        case ok(): return 0
        case error(err): io.println(err.code + ": " + err.message)
                         return 1
    }
}
```

`ok(value)` создаёт успешный результат, `ok()` соответствует `result<void>`. В функции с возвращаемым типом `result<T>` оператор `try` извлекает значение или сразу возвращает ту же ошибку. Для собственной ошибки можно написать `return error("message")` или `return error("code", "message")`. В первом случае код равен `"error"`.

Поля `err.code` и `err.message` — строки. Код `"eof"` означает конец ввода, `"not_found"` — отсутствие файла при чтении, `"invalid_utf8"` — ошибку кодировки, `"io"` — другую ошибку ввода-вывода. Пустая введённая строка и пустой файл дают `ok("")`.

