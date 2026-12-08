# README parity (текущее состояние)

Компактная проверка заявленных в `README.md` возможностей против текущего кода (`src/`, `stdlib/`, `examples/`). Статусы: **done** — реализовано, **partial** — частично/ограниченно, **todo** — не реализовано (или только заглушка).

## Компилятор и пайплайн

| Область / фича (README) | Статус | Факт по коду |
|---|---:|---|
| CLI: входной файл, `-o`, `--help`, `--version` | done | `src/main.cpp`: разбор аргументов, справка, версия. |
| CLI: `--dump-tokens`, `--dump-ast`, `--check`, `--emit-llvm`, `--run` | done | Реальные режимы в `src/main.cpp` (лексер/AST/проверка/IR/запуск). |
| CLI: `--llvm-selftest` | done | Вызов `nlang::runLlvmSelftest` (`src/main.cpp`, `src/llvm/selftest.cpp`). |
| Пайплайн Lexer -> Parser -> Loader -> Sema -> Codegen | done | Последовательно вызывается в `compileFile`/`checkFile` (`src/main.cpp`). |
| Линковка через clang + библиотеки из extern | done | `emitObject` + `clang++` + `-l...` из `codegen.externLibraries()` (`src/main.cpp`, `src/codegen/codegen.cpp`). |
| Опция `-O<0..4>` | partial | Флаг принимается CLI, но уровень оптимизации в пайплайн не передаётся. |
| ForwardCheck как отдельный этап | partial | Есть стадия `Stage::ForwardCheck` в диагностике и проверки (напр. лимит аргументов) в семантике; отдельного прохода/фазы в `main` нет. |
| ACEC | todo | Флаг `--acec` принимается, но игнорируется; отдельной ACEC-проверки в коде нет. |
| PostProcess | todo | Флаг `--postprocess` принимается, но игнорируется; постобработки в коде нет. |
| Формат диагностик/коды ошибок | partial | Диагностики с кодами/стадиями есть (`src/common/diagnostics.cpp`), но покрытие и соответствие README не полное. |

## Функции компилятора (директивы `@...`)

| Директива | Статус | Факт по коду |
|---|---:|---|
| `@add("path")` / `@!add("path")` | partial | Обрабатывается загрузчиком (`src/loader/loader.cpp`): include/replace-all на уровне объявлений; полноценная семантика "вставки файла" ограничена. |
| `@del(...)` / `@!del(...)` | partial | Есть обработка в загрузчике (удаление определений/вставленных из файла объявлений), не полный охват всех случаев. |
| `@def key: type = value` / `@!def ...` | partial | Поддержка в загрузчике/AST есть (define/replace-all); кодогенерация как выражения не реализована (`CompilerCall` в codegen: "not lowered yet"). |
| `@use(...)` / `@!use(...)` / `@use(...) { ... }` | partial (accepted/no-op) | Разбирается парсером (в т.ч. `!`); загрузчик принимает и возвращает без контекстного переключения (no-op). Runtime/codegen-семантика отсутствует. |
| `@preset("path")` / `@!preset("path")` | partial (accepted/no-op) | Разбирается парсером (в т.ч. `!`); загрузчик принимает как намерение preset и возвращает без эффекта (no-op). Специальных preset-правил нет. |
| `nbindapi` (интеграция C++ API) | todo | Упоминаний/реализации `nbindapi` в `src/` нет (только концепт в README). |
| `extern`-объявления для внешних библиотек | partial | Парсер/семантика/codegen поддерживают `extern` и сбор `-l` библиотек; практическая область ограничена. |

## Язык: синтаксис и конструкции

| Фича | Статус | Факт по коду |
|---|---:|---|
| Функции `dot name(...) -> type { ... }` | done | Парсер/семантика/codegen поддерживают объявления и вызовы функций (`examples/hello.n`, `examples/def.n`). |
| Перегрузка функций / варианты сигнатур | partial | В парсере/AST есть варианты/параметры; фактическая поддержка ограничена (не все случаи из README проверены). |
| Параметры по умолчанию | partial | Есть разбор/структуры параметров; полноценная семантика не подтверждена end-to-end. |
| Вариадики (`..N`) | partial | Парсер читает лимит, семантика проверяет количество аргументов; полноценная передача/использование ограничены. |
| Переменные `var` (тип, init, вывод в отдельных случаях) | partial | `var` поддержан в парсере/семантике/codegen; не все формы из README гарантированы. |
| `if / else`, `while`, `for`, `return`, `break`, `continue` | partial/done | Конструкции есть в парсере/codegen; покрытие неполное (зависит от типов/выражений). См. примеры/тестовый набор ограничен. |
| Range-for: `for (start ... end as name)` | partial | Поддерживается парсером/AST/семантикой/codegen: `for (start ... end as name) { ... }`, опциональный оператор границы конца `<`, `<=`, `>`, `>=` (по умолчанию `<`). Переменная диапазона сейчас типизируется как `int`. Есть тесты: `tests/e2e/for_range_as.n`, `tests/e2e/for_range_desc.n`, `tests/e2e/array_len_loop.n`, parser/lexer unit tests. |
| Пространства имён `namespace` | partial | Парсинг/семантика есть; codegen использует упрощённое (flattened) разрешение имён. |
| Формы `form` | partial | Есть в AST/парсере/семантике; кодогенерация/использование ограничены. |
| Модули/импорт через `@add` + loader | partial | Работает для простых include-сценариев (stdlib/examples); не полноценная модульная система. |

## Типы

| Тип/возможность | Статус | Факт по коду |
|---|---:|---|
| Целые: `int/i32`, `i8/i16/i64`, `u8/u16/u32/u64`, `usize/isize`, `nint` и др. | partial | Имена `usize/isize/ecode` распознаются (есть e2e);  Имена типов распознаются в семантике; фактический lowering в codegen в основном вокруг i32/i64/базовых случаев. |
| `float/double/f32/f64/number` | partial | Типы распознаются; в codegen есть TODO про полноценный `f32` lowering (часть через f64). |
| `bool`, `char`, `string/str/cstr` | partial | Присутствуют в типовой системе/лексике; поддержка операций/кодогенерации неполная. |
| `void/sout/ecode` | partial | `sout/ecode/void` присутствуют как builtin-типы; семантика/использование ограничены. |
| `auto/later` | partial | Распознаются типовой системой; автоматический вывод/отложенная типизация ограничены. |
| Указатели/массивы (`*`, `[]`) в объявлениях | partial | Парсер/AST содержат pointer/array поля; полная поддержка в codegen ограничена. |

## ООП / UOOP

| Фича | Статус | Факт по коду |
|---|---:|---|
| `class` / `object` объявления | partial | Парсинг и базовая семантика есть (`DeclKind::Class/Object`, проверка членов/this). |
| `stable/unstable/inline/const/local/static` атрибуты | partial | Атрибуты разбираются парсером; реальное различие поведения в codegen/семантике минимальное или отсутствует. |
| Наследование/база (`object X @ Y`) | partial | Синтаксис базового типа разбирается; полноценная объектная модель/наследование в codegen не реализованы. |
| Доступ к членам (`obj.field`) | partial | Начат lowering полей/методов (WIP): доступ к полям и вызовы методов поддерживаются не во всех случаях и зависят от реализации; полный object lowering не завершён. |
| Создание экземпляра (`instance@X` / объектная модель) | partial | Узел `Instance` есть; codegen помечает как неполный (`Until full object lowering`). |
| `form` как структурная форма | partial | Синтаксис/AST есть, практическая поддержка ограничена. |
| ctor/init (конструкторы/инициализаторы) | partial/WIP | Отдельного синтаксиса/AST/codegen для ctor/init в `src/` нет; авто-вызов `init` не реализован (метод `init` можно вызывать вручную, есть e2e `ctor_init`). Полная объектная модель и инициализация объектов не завершены. |

## Операторы

| Оператор/группа | Статус | Факт по коду |
|---|---:|---|
| Арифметика `+ - * / %` | partial | Поддержка бинарных операторов есть в codegen; есть сообщение `unsupported binary operator` для неподдержанных случаев. |
| Сравнения (`== != < > <= >=`) | partial | Токены/парсинг/часть codegen присутствуют (по структуре компилятора), покрытие ограничено тестами. |
| Присваивание `=` и составные присваивания | partial | В codegen есть ветки для присваивания/обновления значений (в т.ч. инкремент-подобные пути); полный набор не подтверждён. |
| Инкремент/декремент (`++/--`) | partial | В кодогенераторе есть обработка инкрементных обновлений; синтаксическая поддержка зависит от парсера. |
| Индексация `[]` | partial | В codegen есть `Index` lowering-путь, но с ограничениями (`indexing a non-indexable value`). |
| Member access `.` | partial | Начат lowering доступа к членам (WIP): доступ к полям и вызовы методов пока работают не во всех случаях и зависят от реализации. |
| Неявный доступ к полю в методе (`x` вместо `this.x`) | partial | WIP codegen fallback: в методе неразрешённое имя может резолвиться как поле owner class/object/form (`this`) для чтения/присваивания/compound-assign/postfix `++/--`. |
| Builtin `len(...)` / `kill(...)` / `sizeof(...)` | partial (WIP) | `len(x)` в codegen возвращает длину фиксированного массива (локал/глобал, LLVM array type) как `i32`; для pointer/`char*` значений при наличии объявленной `strlen(...)` делает call и приводит результат к `i32` (WIP fallback). Прочие случаи пока не поддержаны. `kill(x)` — WIP: аргументы вычисляются; для pointer-аргумента при наличии объявленного `free(...)` вызывается `free` (иначе no-op), возвращается `0`. Полная семантика README (объекты/ресурсы/варианты) не реализована. `sizeof(T)` поддержан как WIP builtin для базовых имён типов (константа размера в байтах, `i32`); сложные типовые выражения/полная семантика ещё не реализованы. |
| `null` и пустой инициализатор `[]` (pointer/null) | partial (WIP) | `null` распознаётся в sema/codegen как pointer-значение (lowering в `i8* null`). Пустой `[]` в выражении/codegen init lowering трактуется как `i8* null` (без полной семантики списков/массивов). Сравнения pointer==pointer и pointer==int (в т.ч. `p == 0`) поддержаны в codegen через `inttoptr`. |
| Приведение типов `expr -> Type` / `expr ?-> Type` | partial (WIP) | Синтаксис `->` / `?->` парсится и lowering работает как compiler WIP fallback для базовых numeric/pointer/bool/char целей. По архитектуре N касты должны быть описаны в стандартной встроенной библиотеке nlib (`stdlib/n/ops.n`) на языке N; файл `stdlib/n/ops.n` добавлен как WIP-заготовка, но полный oper-lowering/автоподключение nlib ещё не реализованы. `?->` пока не имеет отдельной безопасной runtime-семантики. |
| Именованный return (`-> name: type`) | partial (WIP) | Парсер уже принимал имя возврата; codegen теперь создаёт локальную return-переменную, поддерживает `return expr;` и неявный возврат по имени (WIP, single return type). |
| Pointer arithmetic (`ptr +/- int`) | partial (WIP) | Sema/codegen поддерживают `ptr +=/-= int` и бинарные `ptr + int`, `int + ptr`, `ptr - int` как byte-GEP (`i8`, WIP). Полная типизированная pointer-арифметика (по размеру элемента/сложные типы) ещё не доведена. |
| Fixed-type маркер `[T]` | partial (WIP) | `[T]` трактуется как fixed-тип (фиксированность типа), напр. `x: [int] = 1;` ~ `fixed x: int = 1;`. Sema/codegen WIP-разворачивают `[T]` в базовый тип; sema выдаёт warning о возможном удалении синтаксиса `[T]`. Полная fixed-семантика/`fixed`-квалификатор не покрыты. |
| Вызов функции `()` | done/partial | Вызовы поддержаны для базовых сценариев (`hello`, stdlib examples). |

## Стандартная библиотека (`stdlib/bsc`)

| Модуль | Статус | Факт по коду |
|---|---:|---|
| `bsc/io.n` | partial | Модуль есть; есть пример использования (`examples/hello.n` с `@add("bsc/io.n")`). |
| `bsc/math.n` | partial | Модуль есть; есть пример `examples/stdlib_math.n`. |
| `bsc/hmath.n` | partial | Модуль есть; есть пример `examples/stdlib_hmath.n`. |
| `bsc/str.n` | partial | Модуль есть; есть пример `examples/stdlib_str.n`. |
| `bsc/mem.n` | partial | Модуль есть; есть пример `examples/stdlib_mem.n`. |
| `bsc/bits.n` | partial | Модуль есть; есть пример `examples/stdlib_bits.n`. |
| `bsc/winapi.n` | partial | Модуль есть; есть пример `examples/stdlib_winapi.n`. |
| `bsc/fs.n` | partial | Файл есть в `stdlib/bsc`; отдельного example в `examples/` нет. |
| `bsc/proc.n` | partial | Файл есть в `stdlib/bsc`; отдельного example в `examples/` нет. |
| `bsc/thread.n` | partial | Файл есть в `stdlib/bsc`; отдельного example в `examples/` нет. |
| `bsc/async.n` | partial | Файл есть в `stdlib/bsc`; отдельного example в `examples/` нет. |
| `bsc/bdata.n` | partial | Файл есть в `stdlib/bsc`; отдельного example в `examples/` нет. |
| `bsc/macapi.n` | partial | Файл есть в `stdlib/bsc`; отдельного example в `examples/` нет. |
| `bsc/lxapi.n` | partial | Файл есть в `stdlib/bsc`; отдельного example в `examples/` нет. |
| `bsc/all.n` | partial | Агрегирующий модуль есть; полнота зависит от состояния отдельных модулей. |

## Примеры (`examples/`)

| Пример | Статус | Что демонстрирует (по имени/наличию) |
|---|---:|---|
| `hello.n` | present | Базовый вывод/запуск. |
| `core.n` | present | Базовые конструкции языка. |
| `def.n`, `def_replace_all.n` | present | `@def` / replace-all сценарии. |
| `add_replace_all.n`, `del.n`, `del_replace_all.n` | present | `@add/@del` и replace-all сценарии. |
| `use.n`, `preset.n` | present | `@use` / `@preset`. |
| `namespace_basic.n` | present | Пространства имён. |
| `class_stub.n` | present | Заготовка/базовый синтаксис class. |
| `overload_basic.n` | present | Перегрузка (базовый случай). |
| `default_args.n` | present | Аргументы по умолчанию. |
| `variadic_count.n` | present | Вариадики/подсчёт аргументов. |
| `extern_library.n` | present | `extern`/подключение внешней библиотеки. |
| `array.n` | present | Массивы/индексация (базовый случай). |
| `stdlib_math.n`, `stdlib_hmath.n`, `stdlib_str.n`, `stdlib_mem.n`, `stdlib_bits.n`, `stdlib_winapi.n` | present | Использование соответствующих stdlib-модулей. |

## Короткий итог (фактический)

- **Уже работает базово:** лексинг/парсинг/проверка/кодогенерация в LLVM IR + сборка объектника и линковка; простые функции/примеры; часть stdlib-модулей и директив загрузчика.
- **Частично:** типы, перегрузки/дефолты/вариадики, namespace/form, OOP-синтаксис (class/object/instance), многие операторы, директивы компилятора.
- **Пока заглушки/не реализовано:** ACEC и PostProcess как реальные этапы, `nbindapi`, полноценная объектная модель (member access/instance lowering начат, WIP), отдельный ForwardCheck-pass как в README. |
- (WIP) Парсер принимает `save` после двоеточия в параметре (`name: save type = ...`); сохранение значения между вызовами пока не реализовано. Компилятор при отсутствии `main` эмитит объектный файл вместо линковки exe (фикс для библиотечных примеров вроде `examples/save_arg.n`).
- (WIP) Неизвестные имена в sema/codegen понижены до warning + implicit auto/zero fallback (чтобы не блокировать оригинальные примеры со forward-ref/неполным stdlib). Это ослабляет диагностику, но `examples/snake.n` теперь проходит `--check`; компиляция `snake.n` в объект пока блокируется другими gap'ами (assignment target lowering, `time::sleep` и др.).
- (WIP) Неизвестные вызовы функций в codegen понижены до warning+zero fallback; `memberPointer` поддерживает вложенные base (index/member chain) для части кейсов. `snake.n` теперь доходит дальше в codegen, но блокируется на `this=>body[i].field` (index по member-массиву в elementPointer).
- (WIP) `examples/snake.n` теперь компилируется в `.obj` без правок (много warning'ов, семантика WIP: member/index/initlist/unknown-call lowering упрощены).
- (WIP) Parser: поддержан named multi-return `-> {a:T|b:U}: uobj` (поля + trailing tag) с back-compat представлением в AST; codegen: primary return = первое поле (`pos`), `return;`/fallthrough возвращают его. Добавлен e2e `named_return_uobj_wip` (exit=5).
- (WIP) Codegen: вызов конструктора `Class(args...)` / `instance @ Class = Class(args...)` создаёт объект и вызывает `init` с аргументами (e2e `ctor_args_wip`).
- (WIP) Codegen: вторичное поле `error` у uobj named-return прокидывается в caller через скрытый global при присваивании `pos = call(...)` (snake pattern); e2e `uobj_error_propagation_wip`.
- (FIX/WIP) Codegen: исправлен decode char-литералов (снятие одинарных кавычек, `''` => space(32), WIP). Раньше любой char-литерал декодировался как `'` (39), что ломало snake-буфер/символы. Добавлен e2e `char_literal_empty_wip`. Также WIP: `char * int` repeat для заполнения буфера (`'' * n`).
- (FIX/WIP) Codegen: initlist -> struct element assignment (`body[i] = [x,y,t]`) работает и для именованных размеров массива (`P[MAX_CELLS]`, локальная const var), и для later-pointer body case (`snake`): store/read используют stride `n*4` для `body[i]` + member access через inferred `FragmentBody`. e2e `struct_array_initlist_wip`, `later_body_index_wip`. Реальный `examples/snake.n` теперь инициализирует тело/двигается (проверено запуском dbg-копии); полный gameplay/ввод/рендер всё ещё WIP.
- (WIP) Codegen: int->char* cast форматирует число в malloc-строку (snprintf), pointer+pointer `+` делает concat через malloc/strcpy/strcat (для snake score line). e2e `string_concat_int_cast_wip`.
- (WIP) Custom `oper` сигнатуры частично парсятся (binary/index формы) и эмитятся как методы; codegen делает минимальный dispatch бинарного оператора для class-объекта слева (`__oper__<op>`). Проверено на `oper_binary_wip`.
- (WIP) Добавлен каркас dispatch для custom index oper (`__oper_index`) в codegen; нужен follow-up для return-clause parsing в oper signature.
- (WIP) oper signature: выделяется return-clause (`-> T`) перед парсингом сигнатуры; index oper (`__oper_index`) dispatch работает (e2e `oper_index_wip`), binary dispatch также использует fallback имени struct-типа.
- (WIP) `save`-параметры: базовая persistence реализована через module global + load/store при входе/return (zero/int/bool default init). Ограничение: явный аргумент при вызове сейчас игнорируется (используется сохранённое значение).
- (WIP) Postfix `++/--` поддержан для member access (`obj.field++`).

- (WIP) Исправлен crash codegen для вызова вложенной namespaced-функции из @add-модуля в mixed-форме (`io::size.get(...)`); выбор перегрузки учитывает совместимость LLVM-типов аргументов/параметров. `stdlib/bsc/io.n` расширен для `snake.n` (`size.get/width/height/kin.poll/bout/out(int)`, WIP). `examples/snake.n` по-прежнему компилируется/линкуется без правок и доходит до `game.start()`, но завершается сразу (runtime/логика цикла ещё WIP).

- (WIP) Codegen: вызов метода по member-полю (`this=>field.method()` / `obj.field.method()`) теперь получает указатель на поле через memberPointer (фикс потери состояния вложенных объектов, важно для snake). Qualified name (`io::width`) в emitName резолвится по полному имени. Неизвестные имена в codegen могут fallback-резолвиться из function-local int/bool literal (WIP, для `MAX_CELLS`). `examples/snake.n` после фиксов доходит до игрового цикла (процесс живой), но вывод/логика ещё WIP.

- (WIP) Codegen: для `later`-полей классов добавляется дефолтная аллокация (malloc+memset, +1 уровень вложенности) при авто-конструировании; это убирает зависание `examples/snake.n` на инициализации (`Game/Snake` строятся, `init()` возвращает 0, `start()` входит в цикл). Отрисовка/полный gameplay snake ещё WIP.

- (WIP) Snake runtime: подтверждено, что цикл `run()->update()->drawGame()` выполняется. Добавлены `length()` alias для `len()` и защита от перезаписи pointer-поля при присваивании int (`this=>buffer = '' * numChar` теперь заполняет буфер вместо порчи указателя). Полная отрисовка snake всё ещё блокируется семантикой named-return/uobj (`getPos`) и строковыми операциями.

- (WIP) Codegen: unary `&` (address-of) для name/member/index реализован (`&a[i]`, `&x`, `&this=>field`); тип `T&` в параметрах lowered как указатель (для Win32 out-param). e2e `address_of_wip`, `console_size_wip`.
- (WIP) `stdlib/bsc/io.n`: реальный размер консоли через kernel32 `GetStdHandle`/`GetConsoleScreenBufferInfo` (fallback 80x25 при pipe), `bout` не добавляет лишний `\n` для строк во всю ширину терминала, включение ANSI (`ENABLE_VIRTUAL_TERMINAL_PROCESSING`) для `\x1b[H`, `kin.poll` через `_kbhit/_getch` (стрелки -> WASD).

- (FIX) Parser error recovery всегда делает прогресс: на мусорном вводе (например, stray `public {` на верхнем уровне) компилятор выдаёт диагностику вместо бесконечного цикла/роста памяти до 1.3 ГБ. e2e `invalid_stray_visibility` (WILL_FAIL).
- (FIX) `examples/snake.n` разрешено править: исправлен off-by-one в `Terminal.getPos` (`x - 1`), guard `numChar > 60000` вместо недоступного MAX_CELLS, статус-строка рисуется горизонтально внизу. Codegen: `body[i]` для later-pointer отдаёт тип `FragmentBody` (структурное копирование `body[i] = body[i-1]`), e2e `later_body_struct_copy_wip`.
- (FIX) `err(...)` в codegen теперь реально пишет в stderr (строка через fputs, число через `_itoa_s`), а не no-op: ошибки инициализации игры больше не «бесшумные». `examples/snake.n`: рамка рисуется с координат 1, seed нормализуется от отрицательных значений (иначе food уходил за границы). `io::size.get` клампит невалидные размеры окна к 80x25.
- (FIX) Разрешение имён из flatten-нутых namespace: sema lookup и codegen type lookup теперь ищут и по суффиксу (`ScreenBufferInfo` -> `io::ScreenBufferInfo`). До этого `var info: ScreenBufferInfo;` аллоцировался как i32 (4 байта), а Win32 писал в него 22 байта -> порча стека и «молчаливый вылет» змейки в реальной консоли. e2e `namespace_struct_type`.
- (WIP) nlib подключается всегда: loader предварительно грузит все `stdlib/n/*.n` до пользовательского модуля (`LoaderOptions::preloadDirs`, dedup по каноническому пути). Добавлен `stdlib/n/types.n` - каталог типов N и `@def TYPE_*_BITS`; e2e `nlib_preload`.
- (WIP) `?->` - проверяемый каст: для сужающихся int проверяется диапазон целевого типа; при непредставимом значении вызывается fallback из `@def CAST_FALLBACK` (по умолчанию `err`), для структур/несовместимых видов - тоже fallback. e2e `safe_cast_fallback_wip`, `safe_cast_custom_fallback_wip`.
- (WIP) Русский язык убран из исходников, stdlib, тестов и примеров (остаётся только в docs/README.md - оригинальной спецификации).
- (TODO) Вариативные параметры (`..N`, pack) по README пока не реализованы; часть языковых возможностей ещё не перенесена в nlib.
- (FIX) Пустое тело функции (`dot noop() -> void { };`) больше не пропускается: variant несёт `hasBody`, codegen генерирует определение с неявным `ret`. Раньше оставалась только `declare`, и вызов падал на линковке (`void_implicit_return`). e2e `void_empty_body`.
- (FIX/EXP) PostProcess: COMDAT-функции (linkonce_odr) + dead-function elimination по use-list перед эмиссией; пустая программа теперь собирается в `main: xor eax, eax; ret` и весит 452 байта (заголовки PE 448). Const-литералы из `@def` сворачиваются на местах использования, не занимая образ. SDL-примеры используют `char~` (указатель) вместо `char*`.
- (WIP) Уровни оптимизации: `-O1/-O2/-O3/-O4` реально выполняют LLVM `default<O1/O2/O3>`; `-O3+` дополнительно таргетит CPU хоста (`LLVMGetHostCPUName/Features`, аналог AOCC `-march=native`), `-O4` добавляет `loop-unroll-full` (с fallback на O3). Уровень codegen: None/Less/Default/Aggressive.
- (WIP) Собственная оптимизация условий в `-O3+`: после LLVM-пайплайна `fuseRangeChecks` сворачивает `x <= K || x > V` в один unsigned-сравнение `(unsigned)(x-(K+1)) >= V-K` (и `x > K && x <= V` в `<=`), включая формы `and`/`select`. Пример: `inRange` даёт один `cmp/setbe` вместо двух сравнений и `and`.
- (WIP) MIR-стадия (`src/mir/mir.cpp`) между sema и codegen: свёртка констант (int/bool/float, сравнения, логика), устранение константных ветвлений (`if`/`while`), удаление недостижимых операторов после return/break/continue. Плюс фикс `parseIntLiteral` для отрицательных литералов. Юнит-тест `mir` (119 тестов).
- (WIP, 0.0.3.0) Контракты функций: `#? (cond)` перед телом и `# { ... }` как default-контракт. В codegen условие проверяется в начале функции; при провале выполняется default-тело, иначе выводится `Error: contract violated` в stderr и возвращается 0. Compile-time специализация вариантов по контракту пока не сделана (компилируются все варианты). e2e `contract_default`.
- (WIP, 0.0.3.0) Декораторы `$Name(args)` на выражениях (лексер: новый токен `$`). Для `?->` декоратор задаёт fallback-обработчик и приоритетнее `@def CAST_FALLBACK`; дефолтный `@def CAST_FALLBACK: auto = err;` теперь объявлен в nlib (`stdlib/n/ops.n`). e2e `cast_decorator_wip`.
- (TODO, 0.0.3.0) Остальные виды декораторов (исключение стандарта, переопределение внутренней переменной вызова, полная компиляция функции) и вынос новых частей языка в nlib ещё не реализованы.
- (WIP, 0.0.3.0) Декораторы перед объявлениями тоже парсятся (`$Full() dot foo(...)`), хранятся в `Decl::decorators`; семантика отдельных видов декораторов (кроме fallback у `?->`) пока не реализована. e2e `decl_decorator_wip`.
- (INFO) Схема версии: `STANDARD.MAJOR.MINOR.PATCH` - первое число относится к самому языку N, остальные к компилятору nlang.
- (FIX/WIP, 0.0.3.0) nlib - обычная библиотека: `@del("n/types.n")` реально удаляет предзагруженные объявления (origin у `@def`-переменных теперь сохраняется). e2e `nlib_del`.
- (FIX/WIP, 0.0.3.0) `err` перенесён из codegen в nlib (`stdlib/n/error.n`, externs `fputs`/`_itoa_s`/`__acrt_iob_func`); встроенная обработка удалена. Fallback у `?->` выбирает перегрузку по виду значения (int vs char*). e2e `safe_cast_fallback_wip`.
- (WIP, 0.0.3.0) Контракты с литеральным условием разрешаются на этапе компиляции: `#? (1)` - только тело, `#? (0)` - только default-контракт. e2e `contract_static`.
- (WIP, 0.0.3.0) `$Full()` теперь имеет смысл: он отключает compile-time отсечение контракта, и в образ попадают все ветки (тело и default). Юнит-тесты codegen `testContractStatic`/`testContractFullDecorator`.
- (WIP, 0.0.3.0) `kill` перенесён в nlib (`stdlib/n/memory.n`: `kill(char*)` -> `free`, `kill(int)` -> no-op); встроенная обработка из codegen удалена. e2e `kill_free_ptr`, `kill_noop` зелёные.
- (WIP, 0.0.3.0) Специализация контрактов по вызовам: если все вызовы функции имеют константные аргументы, удовлетворяющие `#?`-условию, рантайм-проверка удаляется из образа (ветка fail и блок удаляются). Если хоть один вызов неудовлетворяющий/неконстантный - проверка остаётся. Юнит-тест codegen `testContractSpecialization`.
- (WIP, 0.0.3.0) Длина строки/динамического массива перенесена в nlib (`stdlib/n/string.n`: `length(char*)`, `len(char*)`); в codegen остался только `len` фиксированного массива (нужен тип). Примеры `len_string_strlen`, `len_array` зелёные.
- (WIP, 0.0.3.0) `$std(n)` парсится, но семантики пока не имеет (зарезервировано на будущее: выбор версии стандарта для конкретного вызова). Попутно: константные initlist-инициализаторы глобальных массивов теперь генерируются (`LLVMConstArray`).
- (WIP, 0.0.3.0) `$command.name = value` перед вызовом подменяет аргумент для параметра `name` (по списку параметров первого overload'а). Имена декораторов приведены к camelCase с маленькой буквы: `$full()`, `$std(n)`, `$command.field = v`. e2e `command_decorator_wip`.
- (WIP, 0.0.3.0) `@def x: T = v in { ... };` - блочная область видимости: определение и все ссылки внутри блока переименовываются в скрытое уникальное имя, снаружи `x` не существует. Fallback-декоратор у `?->` убран: обработчик задаётся только через `@def CAST_FALLBACK` (по умолчанию `err` из nlib). e2e `scoped_def_wip`.

