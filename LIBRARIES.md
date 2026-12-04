# Локальные библиотеки ION

Для двух соседних проектов `app/` и `numbers/` достаточно следующих файлов.

**`numbers/ion.json`**

```json
{"name": "numbers", "kind": "lib"}
```

**`numbers/src/lib.ion`**

```ion
public export arithmetic;
public use arithmetic.increment;
```

**`numbers/src/arithmetic.ion`**

```ion
public int increment(int value) {
    return value + 1;
}
```

**`app/ion.json`**

```json
{"name": "demo", "dependencies": {"numbers": {"path": "../numbers"}}}
```

**`app/src/main.ion`**

```ion
import numbers as n;

int main() {
    return n.increment(41);
}
```

В каталоге `app` команда `ion run` собирает оба пакета и возвращает код 42. Компилятор объединяет исходники приложения и транзитивных зависимостей в один модуль LLVM.

## Имена и видимость

- Поле `entry` переопределяет корневой файл. По умолчанию это `src/main.ion` для приложения и `src/lib.ion` для библиотеки.
- `export detail;` подключает внутренний модуль, а `public export arithmetic;` открывает модуль пользователям. Корневой файл ищет дочерние модули рядом с собой. Дочерний модуль `arithmetic.ion` ищет свой модуль `stats` в `arithmetic/stats.ion`.
- `public` открывает отдельную функцию. `public use arithmetic.increment;` дополнительно открывает её под именем `increment` текущего модуля.
- `import numbers.arithmetic as math;` позволяет вызвать `math.increment(value)`. Имя пакета в импорте берётся из ключа в `dependencies`. Для прямого импорта библиотеку объявляют в собственном манифесте.
- Путь зависимости считается от каталога её манифеста-потребителя. Все пакеты собираются под таргет и профиль корневой сборки.
