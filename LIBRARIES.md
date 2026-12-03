# Локальные библиотеки ION

Для двух соседних проектов `app/` и `numbers/` достаточно следующих файлов.

**`numbers/ion.json`**

```json
{"name": "numbers", "kind": "lib"}
```

**`numbers/src/lib.ion`**

```c
public export arithmetic;
public use arithmetic.increment;
```

**`numbers/src/arithmetic.ion`**

```c
public mut i32 increment(move mut i32 value) {
    value++;
    return move value;
}
```

**`app/ion.json`**

```json
{"name": "demo", "dependencies": {"numbers": {"path": "../numbers"}}}
```

**`app/src/main.ion`**

```c
import numbers as n;

i32 main() {
    mut i32 value = 41;
    value = n.increment(move value);
    return value;
}
```

В каталоге `app` команда `ion run` собирает оба пакета и возвращает код 42. В каталоге `numbers` команда `ion build` создаёт статический архив в `build/<target>/<profile>/`. Архив содержит объекты своего пакета. При сборке приложения CLI также передаёт линкеру архивы транзитивных зависимостей.

## Имена и видимость

- Поле `entry` переопределяет корневой файл. По умолчанию это `src/main.ion` для приложения и `src/lib.ion` для библиотеки.
- `export detail;` подключает внутренний модуль, а `public export arithmetic;` открывает модуль пользователям. Корневой файл ищет дочерние модули рядом с собой. Дочерний модуль `arithmetic.ion` ищет свой модуль `stats` в `arithmetic/stats.ion`.
- `public` открывает отдельную функцию. `public use arithmetic.increment;` дополнительно открывает её под именем `increment` текущего модуля.
- `import numbers.arithmetic as math;` позволяет вызвать `math.increment(move value)`. Имя пакета в импорте берётся из ключа в `dependencies`. Для прямого импорта библиотеку объявляют в собственном манифесте.
- Путь зависимости считается от каталога её манифеста-потребителя. Все пакеты собираются под таргет и профиль корневой сборки. `ion clean` удаляет кэш этой сборки.

При повторной сборке линкер берёт готовые статические архивы из `.ion/cache/` корневого проекта. Сборщик сверяет исходники библиотеки, интерфейсы её импортов, компилятор, таргет и фактические флаги сборки. Изменение тела функции обновляет архив её библиотеки. Если публичная сигнатура сохранилась, архивы потребителей можно использовать повторно.
