# Общие модули для лабораторных 3–5

C++-модули и их CMake находятся в этой папке. Python-код чтения
MongoDB находится в [python/corpus.py](python/corpus.py).

- Цель CMake `mai_tokenizer`: собственные правила токенизации UTF-8.
  `iter_tokens(text, bytes, sink, context)` выдаёт токены по одному.
  Указатель живёт только до возврата из callback; для хранения скопировать
  указанное число байт. Возврат false из callback прерывает проход.
  `TokenBuffer` — необязательный буфер одного документа; полученные
  представления действуют до clear, следующей tokenize или уничтожения.
- Цель `mai_corpus`: LibYAML читает соединение, MongoDB C Driver выдаёт
  принятые документы потоковым курсором. Поля `Document` заимствованы до
  следующего `next_document` или закрытия курсора. Перед первым чтением
  вызвать `init_corpus`, после закрытия всех курсоров — `cleanup_corpus`.
  Код статуса: 1 — запись, 0 — конец, −1 — ошибка. Для контроля содержимого
  `CorpusDigest` считает длины и байты ID и text в том же формате, что Python.
- В обоих заголовках нет STL-типов. Строка и динамический массив STL используются
  внутри `tokenizer.cpp`, только для токенизации. Индексов и поиска здесь нет.

Для соседней работы подключить этот каталог через `add_subdirectory` и связаться
с нужными целями. Не копировать код токенизации в другую лабораторную. Через
`-DMAI_TOKENIZER_ONLY=ON` можно собрать токенизатор отдельно от БД.
Ни один C++-модуль не запускает Python.

Требуется Windows 10 1903+ с системной ICU и MinGW-w64 x64 с импортной
библиотекой `libicu.a`. Для сборки с MongoDB выполнить `install-deps.ps1`
в PowerShell: исходники C-драйвера 2.1.2 и LibYAML 0.2.5 проверяются по
SHA-256, компилируются и устанавливаются в локальную `.deps/install`.
Эта сборка драйвера предназначена для локального сервера из конфига робота:
TLS, SCRAM, SRV и сжатие в ней выключены. Для иного развертывания потребуется
драйвер с соответствующими возможностями.

Для C++-тестов лабораторных 3–5 скрипт также устанавливает GoogleTest 1.17.0.
Если MongoDB C Driver и LibYAML уже установлены, достаточно выполнить
`../shared/install-deps.ps1 -GoogleTestOnly` из папки лабораторной.
После сборки запустите `ctest --test-dir build --output-on-failure`.
CTest запускает GoogleTest и проверяет CLI по заданным результатам.
Чтобы добавить тест чтения MongoDB, передайте CMake параметр
`-DMAI_TEST_MONGODB_CONFIG=путь_к_YAML`.
Для сборки программы без GoogleTest можно задать CMake параметр
`-DBUILD_TESTING=OFF`.

Первичные справочники: [сборка C-драйвера](https://www.mongodb.com/docs/languages/c/c-driver/current/install-from-source/),
[TLS-параметры](https://www.mongodb.com/docs/languages/c/c-driver/current/security/tls/),
[системная ICU в Windows](https://learn.microsoft.com/en-us/windows/win32/intl/international-components-for-unicode--icu-).

## Отчёты

Отчёты оформлены по образцу ЛР № 2. Исходник `report.tex` или
`evaluation.tex` собирается в PDF с помощью Tectonic (XeLaTeX).
Нужны шрифты Times New Roman и Consolas. При переносе отчёта вместе
с исходником нужно взять графики по указанным в нём относительным путям.

Для пересборки после ручной правки из корня репозитория выполните:

```powershell
& ./.venv/Scripts/python.exe shared/python/report_tex.py lab03-tokenization/report/cpp/report.tex
```

Скрипты `build_report*.py` формируют TeX и PDF из результатов прогона.
Повторная генерация обновляет содержимое TeX по материалам эксперимента.
