<!--
--==:: N Language. ::==--
Module: N -> Documentation -> Modules
-->

# Разделение модулей N

Этот файл описывает действующие границы исходников и CMake-целей, а не план
будущего рефакторинга. Стрелки в хедерах файлов обозначают **иерархию модуля**,
а не порядок выполнения или разрешение на зависимость.

## 1. Порядок компиляции

```text
Driver
  -> Lexer -> Parser -> Loader
  -> Analyzer
  -> ForwardCheck
  -> MIR
  -> Codegen
  -> Compiler Preparation: function(mem2reg)
  -> ACEC precheck                  [только --acec]
  -> Post-Processing: O0–O4
  -> ACEC postcheck                 [только --acec]
  -> Emission -> Linker             [для executable]
```

Loader повторно использует Lexer/Parser для подключаемых файлов, предварительно
загружает `stdlib/n` и выбирает `$target`-декларации. Analyzer завершает разрешение
имён и проверку типов **до** явного вызова ForwardCheck драйвером.

`--check` заканчивается после Analyzer/ForwardCheck: он не запускает MIR, LLVM,
ACEC, Post-Processing или линкер. `--acec` включает обе проверки IR, но не меняет
выбранный уровень оптимизации. `--emit-llvm` и `--emit-obj` завершают работу после
соответствующей эмиссии; без `main` драйвер по умолчанию выбирает объектный файл.

## 2. Владельцы ответственности

| Модуль / CMake-цель | Исходники и интерфейсы | Отвечает за | Не отвечает за |
| --- | --- | --- | --- |
| Core / `nlang_core` | `src/{common,lexer,parser,ast,loader,sema,mir}`; `include/nlang/` с теми же каталогами | Исходники, токены, AST, импорты, имена, типы, AST-based MIR | LLVM, ACEC, линковку |
| ForwardCheck / `nlang_forwardcheck` | `src/sema/forward_check.cpp`; `include/nlang/sema/forward_check.h` | Предварительные проверки lifetime, указателей, границ, передачи данных потокам | Изменение AST, оптимизации, доказательство всей программы |
| LLVM plumbing / `nlang_llvm` | `src/llvm/{target,verify,passes}.cpp`; соответствующие хедеры | Target machine, data layout, LLVM verification, выполнение заданного pass pipeline | Выбор этапов компиляции и политики оптимизации |
| Backend / `nlang_backend` | `src/codegen/{codegen,prepare}.cpp`; `include/nlang/codegen/` | Lowering, ABI, compiler-side специализации, подготовку IR, эмиссию | Неявный запуск ACEC или Post-Processing при эмиссии |
| ACEC / `nlang_acec` | `src/acec/{acec,leaks}.cpp`; `include/nlang/acec/acec.h` | Read-only анализ LLVM IR: память, lifetime, утечки, эвристики shared-access | **Любые преобразования и оптимизации IR** |
| Post-Processing / `nlang_postprocess` | `src/postprocess/postprocess.cpp`; `include/nlang/postprocess/postprocess.h` | LLVM-оптимизации уже подготовленного IR | Lowering AST, диагностику владения, управление ACEC |
| Pipeline / `nlang_pipeline` | `src/pipeline/backend.cpp`; `include/nlang/pipeline/backend.h` | Порядок Preparation → ACEC → Post-Processing → ACEC, остановку при ошибке | Собственные passes, CLI, линковку |
| Driver / `nlang` | `src/main.cpp`, `src/llvm/selftest.cpp` | CLI, frontend orchestration, явный ForwardCheck, backend pipeline, выбор output, запуск линкера | Реализацию анализов и оптимизационных passes |
| Stdlib / не CMake-цель | `stdlib/n`, `stdlib/bsc` | Языковые helpers, runtime wrappers, FFI | Реализацию компиляторных проверок |

`nlang_core` пока объединяет несколько логических модулей в одну статическую
библиотеку. ForwardCheck расположен рядом с sema, но собирается **отдельной**
целью. `src/llvm/selftest.cpp` входит в executable, не в `nlang_llvm`.

## 3. Разрешённые зависимости

Стрелка означает «левая цель зависит от правой»; перечислены прямые связи
`target_link_libraries`:

```text
nlang              -> nlang_pipeline, nlang_forwardcheck
nlang_pipeline     -> nlang_backend, nlang_acec, nlang_postprocess
nlang_backend      -> nlang_core, nlang_llvm
nlang_acec         -> nlang_core, nlang_llvm
nlang_postprocess  -> nlang_llvm
nlang_forwardcheck -> nlang_core
nlang_llvm         -> LLVM::LLVMC
nlang_core         -> стандартная библиотека C++
```

- Core и ForwardCheck не включают LLVM и не зависят от backend.
- Backend не включает ACEC или Post-Processing; их вызывает только Pipeline.
- ACEC и Post-Processing не зависят друг от друга или от Pipeline.
- Общие диагностики и AST принадлежат Core, LLVM utilities — `nlang_llvm`.
- Наличие `runVerifiedPasses` в общей LLVM-библиотеке не разрешает вызывать его
  из ACEC: техническая доступность символа не меняет контракт модуля.
- Внутренний `src/acec/leaks.h` не становится общим API других стадий.

## 4. Контракты API и изменения данных

| API | Вход | Допустимый результат / изменение |
| --- | --- | --- |
| `Analyzer::analyze()` | AST, sources | SemanticModel и диагностики; без запуска ForwardCheck |
| `runForwardChecks()` | `const Module&`, `const SemanticModel&` | Только диагностики и локальные факты анализа |
| `optimizeModule()` | `Module&` | AST-based MIR: folding, упрощение ветвей, удаление мёртвых statements |
| `Codegen::generate()` | Typed AST, SemanticModel, target | Новый LLVM module и target machine; lowering, специализация guards, удаление неиспользуемых функций |
| `prepareCompilerIR()` | LLVM module, target machine | Проверенный `function(mem2reg)`; нормализация принадлежит компилятору |
| `runAcec()` | Валидный LLVM module | Диагностики и success/failure; **IR до и после побайтово одинаков** при печати через LLVM |
| `runPostProcessing()` | LLVM module, target machine, O0–O4 | Преобразованный и проверенный IR; без вызовов ACEC |
| `runBackendPipeline()` | Module, machine, options, diagnostics | Выполнение этапов по порядку; `false` немедленно прекращает pipeline |
| `Codegen::emitIR()` / `emitObject()` | Готовый валидный IR | Файл IR / объекта; без повторного запуска оптимизационного pipeline |

`Codegen` владеет LLVM context, module, builder и target machine; возвращаемые
handles — заимствованные. Анализаторы и Pipeline не освобождают их. Native code
selection в LLVM object emission неизбежно использует настройки target machine;
это не дополнительный запуск Post-Processing и не оптимизация со стороны ACEC.

`runVerifiedPasses()` проверяет IR до и после passes и включает LLVM verify-each.
Отклонённые входы не передаются оптимизатору. Ошибка уже начатого преобразования
не обещает rollback: такой module больше нельзя эмитировать. Успешный возврат
проверки безопасности также не разрешает добавлять спекулятивные `noalias`,
`nonnull` или overflow flags.

### Оптимизации

- **До ACEC:** MIR, lowering и специализации Codegen, compiler preparation.
- **Внутри ACEC:** никаких оптимизаций, нормализации или вставки инструкций.
- **После precheck:** только Post-Processing; затем обязательный postcheck,
  если пользователь выбрал `--acec`.
- O0: без LLVM optimization passes в Post-Processing; Preparation всё равно есть.
- O1–O3: `default<O1>`, `default<O2>`, `default<O3>` соответственно.
- O4: `default<O3>,function(loop-unroll-full)`.

## 5. ACEC: память, утечки и ограничения

`src/acec/acec.cpp` содержит проверки обращений к памяти, lifetime и shared-access.
`src/acec/leaks.cpp` отдельно отслеживает владение внешними `malloc`, `calloc`,
`realloc` / `free` по путям CFG: `Live`, `Released`, `Escaped`. Учитываются null,
алиасы, локальные pointer slots, PHI/select и ранние возвраты. При неудаче
`realloc` прежнее выделение остаётся живым; при успехе прежнее владение снимается.

| Диагностика | Значение | Результат |
| --- | --- | --- |
| `Error [7:02:09]` | Обнаруженная утечка: живое владение на выходе без освобождения / передачи | Сборка останавливается |
| `Warning [7:02:10]` | Возможная утечка, зависящая от пути | Предупреждение |
| `Warning [7:02:11]` | Неполный анализ или неоднозначный zero-size `realloc` | Предупреждение, не доказательство безопасности |

Внешние `exit`, `_Exit`, `_exit`, `quick_exit`, `abort`, `llvm.trap` завершают
анализируемый путь без leak-at-return сообщения. Пользовательская функция с телом
и тем же именем не получает такого исключения. Возврат указателя, запись во
внешнее хранилище и передача неизвестному вызову считаются escape.

Анализ ограничен бюджетами: 1024 состояния, 100000 шагов, 4096 фактов на состояние,
65536 сохраняемых фактов, 64 члена pointer aggregates. Нужны отдельные улучшения
для межпроцедурного владения, allocator wrappers, `new/delete`, `mmap/munmap`,
`HeapAlloc/HeapFree`, исключений и полноценной модели happens-before. Неизвестный
вызов может скрыть утечку за escape; shared-access warning не доказывает data race.
Успешный ACEC **не является сертификатом безопасности программы**.

Формат диагностик `[stage:section:code]` принадлежит `common/diagnostics`:
Lexer = 1, Parser = 2, Sema = 3, ForwardCheck = 4, Backend = 5, Driver = 6, ACEC = 7.

## 6. Stdlib, платформы и артефакты

- `stdlib/n` — предварительно загружаемый языковой слой.
- `stdlib/bsc` — единая структура runtime-модулей. Windows/Linux-реализации
  остаются в тех же файлах и выбираются `$target`, без копии `bsc` для Linux.
- Поддерживаемые backend-комбинации: x86-64 / AArch64 × Windows / Linux.
  Cross-emission объекта не означает наличие cross-linker, sysroot и runtime.
- `build/` содержит только CMake/build/test-артефакты; `linux-build` не создаётся.
- `.playground/` игнорируется Git и хранит внутренние эксперименты и отчёты.
- `third_party/` — внешний код, не объект массовой очистки или добавления хедеров.

## 7. Файловые хедеры

C++, N и Rust используют комментарии своего языка:

```cpp
// --==:: N Language. ::==--
// Module: N -> Compiler -> ACEC -> Leaks
```

CMake, shell, PowerShell и Python используют те же две строки с `#` вместо `//`.
У shell/Python shebang остаётся первой строкой. Хедер C++ стоит до `#pragma once`.
Иерархия отражает ответственность файла: `Compiler`, `Stdlib`, `Tests`, `Examples`
или `Build`, затем подсистему и конкретный компонент / fixture.

Стандарт распространяется на собственные исходники, тестовые программы и
build/test-скрипты. Внешний код, generated output, бинарники, JSON и файлы
`*.expect.exitcode` не получают комментарии, которые ломают их формат.
README и игнорируемые внутренние эксперименты не изменяются массово.

Удаляются неиспользуемые флаги, вычисления без эффекта, пустые заглушки и
устаревшие пояснения. Сохраняются комментарии о реальных ABI-ограничениях,
неочевидных инвариантах, контрактах API и ожидаемом поведении тестов.

## 8. Проверка границ

- `tests/unit/pipeline_test.cpp`: ACEC не меняет IR; Preparation владеет mem2reg;
  precheck останавливает оптимизацию; Post-Processing работает независимо;
  результат O0–O4 на проверяемых безопасных примерах одинаков с ACEC и без него.
- `tests/unit/acec_test.cpp`: память, утечки, CFG/realloc/termination и неизменность IR.
- `tests/e2e/check_leaks.cmake`: диагностики, O0–O4, target triples и отсутствие
  нового output при отклонении компиляции.
- `tests/safety/cases.json`, `tests/safety/compare.py`: воспроизводимые классы угроз
  C++/Rust/N; известные пропуски фиксируются честно, UB-программы не исполняются.

```sh
cmake -S . -B build -DNLANG_FETCH_LLVM=OFF
cmake --build build -j 2
ctest --test-dir build --output-on-failure -j 2
python3 tests/safety/compare.py
```

Новая оптимизация добавляется в MIR/Backend или Post-Processing с регрессией,
а не прячется внутри ACEC. Новая safety-проверка не переписывает IR. Изменение
порядка этапов требует согласованного обновления Pipeline, этого документа и
boundary-тестов.
