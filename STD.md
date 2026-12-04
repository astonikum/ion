# Стандартная библиотека ION

Модули `std` поставляются с CLI. Их можно импортировать в приложении и в локальной библиотеке без записи в `dependencies`.

```ion
import std.io
import std.str

int main() {
    string greeting = "Привет, " + "мир"
    io.println(greeting)
    io.println(str.len(greeting))
    return 0
}
```

## Числовые типы

| Разрядность | Знаковый | Беззнаковый | Вещественный |
| --- | --- | --- | --- |
| 8 | `byte` | `ubyte` | |
| 16 | `short` | `ushort` | |
| 32 | `int` | `uint` | `float` |
| 64 | `long` | `ulong` | `double` |

Размеры одинаковы на всех поддерживаемых платформах. Прежние имена `i8`–`i64`, `u8`–`u64`, `f32` и `f64` остаются псевдонимами. В числовых литералах сохраняются суффиксы разрядности, например `255u8` и `1.5f32`.

## Строки

`string` хранит неизменяемый текст в UTF-8. Переменной `mut string` можно присвоить другую строку. Литералы заключаются в двойные кавычки и поддерживают экранирование JSON, включая `\n`, `\"` и `\u0000`. Оператор `+` соединяет строки. Операторы `== != < <= > >=` сравнивают последовательности кодовых точек лексикографически с учётом регистра. Нормализация Unicode автоматически не выполняется.

| Модуль | Функции |
| --- | --- |
| `std.str` | `len(string)` возвращает число кодовых точек типа `ulong`. Для `"🌍"` это 1, для `"🇷🇺"` это 2. |
| `std.str` | `contains(s, needle)`, `starts_with(s, prefix)`, `ends_with(s, suffix)` возвращают `bool`. Сравнение учитывает регистр и поддерживает `\u0000`. |
| `std.io` | `print(x)` и `println(x)` выводят строку, число или `bool`. `read_line()` возвращает `result<string>`, убирая завершающий LF или CRLF. |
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

int main() {
    switch(copy_text("input.txt", "output.txt")) {
        case ok(): return 0
        case error(err): io.println(err.code + ": " + err.message)
                         return 1
    }
}
```

`ok(value)` создаёт успешный результат, `ok()` соответствует `result<void>`. В функции с возвращаемым типом `result<T>` оператор `try` извлекает значение или сразу возвращает ту же ошибку. Для собственной ошибки можно написать `return error("message")` или `return error("code", "message")`. В первом случае код равен `"error"`.

Поля `err.code` и `err.message` — строки. Код `"eof"` означает конец ввода, `"not_found"` — отсутствие файла при чтении, `"invalid_utf8"` — ошибку кодировки, `"io"` — другую ошибку ввода-вывода. Пустая введённая строка и пустой файл дают `ok("")`.


## Операции для компилятора

| Вызов | Результат |
| --- | --- |
| `str.byte_len(s)`, `str.byte_at(s, index)` | Длина UTF-8 в байтах типа `ulong`. Байтовое значение от 0 до 255 типа `int` или −1 за концом. |
| `str.from_scalar(cp)` | Преобразует кодовую точку типа `int` в `result<string>`. Суррогаты и значения за пределами Unicode дают `range`. |
| `fs.canonical(path)` | Возвращает полный путь к существующему файлу или каталогу с разрешением символических ссылок, либо ошибку с кодом `path`. |
| `str.slice(s, start, end)` | `result<string>` для полуинтервала байтов. Границы должны попадать между кодовыми точками, ошибка имеет код `range`. |
| `fs.append_text(path, text)` | Добавляет UTF-8 в конец файла, при необходимости создаёт файл. Возвращает `result<void>`. |
| `fs.temp_text(text)` | Возвращает путь к новому временному файлу как `result<string>`. При обычном завершении процесса runtime удаляет файл. |
| `process.args()`, `process.windows()` | Массив `arrays<string>` с именем программы в позиции 0 и признак Windows соответственно. |
| `process.run(args)`, `process.run_input(args, path)` | Синхронно запускают программу по массиву аргументов. Второй вариант читает стандартный ввод дочернего процесса из файла. Возвращают `result<int>` с кодом выхода либо ошибку запуска. |


## Математика

`abs`, `min`, `max` и `clamp(x, low, high)` работают с целыми и вещественными числами и сохраняют числовой тип. `clamp` вычисляет `min(max(x, low), high)`. Для минимального знакового целого `abs` возвращает исходное значение.

Остальные числовые функции принимают `float` или `double` и возвращают число той же разрядности. В вызове с несколькими аргументами используйте один числовой тип.

| Группа | Функции `std.math` |
| --- | --- |
| Степени и корни | `pow`, `sqrt`, `cbrt`, `hypot` |
| Экспоненты и логарифмы | `exp`, `exp2`, `expm1`, `log` (натуральный), `log2`, `log10`, `log1p` |
| Тригонометрия в радианах | `sin`, `cos`, `tan`, `asin`, `acos`, `atan`, `atan2(y, x)` |
| Гиперболические функции | `sinh`, `cosh`, `tanh`, `asinh`, `acosh`, `atanh` |
| Округление | `floor`, `ceil`, `trunc`, `round` (половины от нуля) |
| Остатки и арифметика | `fmod`, `remainder`, `copysign`, `fdim`, `nextafter`, `fma(x, y, z)` |
| Специальные функции | `erf`, `erfc`, `tgamma`, `lgamma` |
| Константы типа `double` | `pi()`, `tau()`, `e()` |
| Проверки с результатом `bool` | `is_nan`, `is_inf`, `is_finite`, `sign_bit` |

## Фиксированные массивы

`T[N]` — встроенный тип массива из `N` элементов. Длина задаётся целым десятичным литералом и может быть нулевой. Массивы можно передавать в функции и возвращать из них по значению. Индексы начинаются с нуля и проверяются во время выполнения. Для изменения элемента объявите переменную с `mut`. Запись `T name[N]` тоже поддерживается для локальных переменных.

```ion
import std.array

int[3] increase_first(int[3] values) {
    mut int[3] copy = values
    copy[0] += 1
    return copy
}

int main() {
    int[3] items = {10, 20, 30}
    int[3] changed = increase_first(items)
    if (array.len(changed) != 3) { return 1 }
    return changed[0] - 11
}
```

## Растущие коллекции

Коллекции принимают скалярные типы `string`, `bool`, целые и вещественные числа. Ключами `maps<K, V>` могут быть строки, целые числа и `bool`. При присваивании и передаче в функцию переменные делят одну коллекцию. Методы меняют её содержимое даже при неизменяемой привязке.

| Модуль | Тип и конструктор | Операции |
| --- | --- | --- |
| `std.array` | `arrays<T>`, `array.new<T>()` | `push(a, value)`, `pop(a)`, `get(a, index)`, `set(a, index, value)`, `insert(a, index, value)`, `remove(a, index)`, `join(a, separator)` для массива строк |
| `std.stack` | `stacks<T>`, `stack.new<T>()` | `push(s, value)`, `peek(s)`, `pop(s)`. Последний добавленный элемент извлекается первым. |
| `std.heap` | `heaps<T>`, `heap.new<T>()` | `push(h, value)`, `peek(h)`, `pop(h)`. Сначала извлекается минимальный элемент. Значения NaN извлекаются после остальных чисел. |
| `std.map` | `maps<K, V>`, `map.new<K, V>()` | `set(m, key, value)` добавляет или заменяет значение, `get(m, key)` читает его, `has(m, key)` и `remove(m, key)` возвращают `bool`. |

Во всех четырёх модулях `len(collection)` возвращает `ulong`, а `clear(collection)` удаляет все элементы. Индексы растущего массива имеют тип `ulong`. `insert` допускает индекс, равный текущей длине. Чтение или удаление элемента возвращает `result<T>`, `array.set` и `array.insert` возвращают `result<void>`. Ошибки границ и чтение из пустого массива, стека или кучи дают код `range`. Отсутствующий ключ при `map.get` даёт `not_found`.

`array.new()`, `stack.new()` и `heap.new()` создают коллекции строк. Тип `strings` — псевдоним `arrays<string>`. При переходе со `std.list` замените импорт и вызовы `list.*` на `std.array` и `array.*`.

```ion
import std.array
import std.heap
import std.map
import std.stack

result<string> next_job() {
    arrays<int> ids = array.new<int>()
    array.push(ids, 42)
    array.push(ids, 7)

    heaps<int> pending = heap.new<int>()
    heap.push(pending, try array.get(ids, 0))
    heap.push(pending, try array.get(ids, 1))

    maps<int, string> jobs = map.new<int, string>()
    map.set(jobs, 7, "index")
    map.set(jobs, 42, "export")

    stacks<string> history = stack.new<string>()
    stack.push(history, try map.get(jobs, try heap.pop(pending)))
    return stack.pop(history)
}
```

## Системные API

Операции с ОС, которые могут завершиться ошибкой, возвращают `result<T>`. Пути и переменные окружения передаются в UTF-8. Относительные пути разрешаются от текущего рабочего каталога процесса.

| Модуль | Функции |
| --- | --- |
| `std.fs` | `exists(path)`, `is_file(path)`, `is_dir(path)` возвращают `result<bool>`. Для отсутствующего пути результат равен `ok(false)`. Проверки следуют по символическим ссылкам. `size(path)` возвращает размер обычного файла в байтах как `result<ulong>`. |
| `std.fs` | `mkdir(path)` создаёт один каталог, `mkdir_all(path)` создаёт отсутствующие родительские каталоги. Существующий каталог считается успехом. `list_dir(path)` возвращает `result<arrays<string>>` с именами без `.` и `..`. Порядок задаётся файловой системой. |
| `std.fs` | `rename(old, new)` переименовывает путь и может заменить существующий файл. `remove_file(path)` удаляет файл, `rmdir(path)` удаляет пустой каталог. |
| `std.fs` | `read_bytes(path)` возвращает `result<arrays<ubyte>>`. `write_bytes(path, bytes)` перезаписывает файл, `append_bytes(path, bytes)` дописывает байты. Оба вызова создают файл при его отсутствии. |
| `std.path` | `separator()` даёт разделитель ОС. `join(left, right)` объединяет компоненты, а абсолютный правый путь возвращает отдельно. В Windows правый путь с буквой диска также имеет приоритет. `basename(path)` возвращает имя последнего компонента, `parent(path)` — каталог или `"."` для одиночного относительного имени. `extension(path)` возвращает последнее расширение с точкой или `""`. У `.profile` расширения нет. Эти функции работают со строками путей без обращения к диску. |
| `std.process` | `pid()` возвращает идентификатор текущего процесса как `ulong`. `cwd()` и `executable()` возвращают `result<string>`. `chdir(path)` меняет рабочий каталог текущего процесса. |
| `std.env` | `get(name)` возвращает `result<string>`. Отсутствующая переменная даёт `not_found`, пустая — `ok("")`. `set(name, value)` и `unset(name)` меняют окружение процесса и его последующих дочерних процессов. |
| `std.os` | `platform()` возвращает `"macos"`, `"linux"`, `"windows"` или `"unix"`. `arch()` возвращает архитектуру программы. `cpu_count()` даёт число логических процессоров как `ulong`. `hostname()` возвращает `result<string>`. |
| `std.time` | `unix_ms()` возвращает `result<long>` с миллисекундами от начала эпохи Unix. `monotonic_ns()` возвращает `result<ulong>` для измерения интервалов. `sleep_ms(ms)` приостанавливает текущий поток и возвращает `result<void>`. |
| `std.io` | `is_terminal(stream)` проверяет, связан ли поток с терминалом. Используйте `0` для stdin, `1` для stdout, `2` для stderr. `flush()` записывает буфер stdout, `write_error(text)` пишет в stderr без перевода строки. |

Команды записи, удаления и переименования файлов, изменения каталога и окружения возвращают `result<void>`. Для новых операций с файлами среди кодов ошибок есть `not_found`, `permission`, `already_exists`, `invalid_argument` и `io`.

```ion
import std.array
import std.fs
import std.path
import std.process
import std.time

result<ulong> write_sample() {
    string work = try process.cwd()
    string folder = path.join(work, "output")
    try fs.mkdir_all(folder)

    arrays<ubyte> bytes = array.new<ubyte>()
    array.push(bytes, 0)
    array.push(bytes, 255)

    ulong start = try time.monotonic_ns()
    try fs.write_bytes(path.join(folder, "sample.bin"), bytes)
    ulong finish = try time.monotonic_ns()
    return ok(finish - start)
}
```
