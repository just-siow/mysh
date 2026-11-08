# Подробный разбор mysh

Версия от 08.11.2026. Это учебная оболочка на C, а не GNU Bash. Здесь разобраны **все функции из src**: объяснение по порядку действий, затем полный текст функции с номерами строк из этого архива. Длинные функции удобнее читать по одному пункту объяснения, находя соответствующую ветку в коде. Структуры из заголовков разобраны в конце.

## Что изменено под стиль с пар

Табуляция, обычные if/else, явные циклы, фигурные скобки у веток. Сложные вложенные условные выражения раскрыты в jobs, parser, exec, redir, lexer и редакторе. Повторяющийся выбор знака перенаправления вынесен в redirect_name. В коде оставлены короткие русские комментарии там, где причина действия не очевидна.

В примерах с пар хорошо видна последовательность pipe, fork, dup2, close, waitpid. Здесь та же основа, но для нескольких команд нужны ещё таблица процессов, группа задания и передача терминала. Без них не пройдут проверки Ctrl+Z, fg, bg и остановки одной стадии конвейера. Семaфоры и задача философов показывают другие способы синхронизации; переносить их в оболочку ради сходства не требуется.

## Что просит ТЗ

Исходное ТЗ требует полный интерпретатор: прочитать текст, выделить токены, построить дерево и запустить процессы средствами POSIX. Bash — эталон поведения для поддерживаемых возможностей, а не требование реализовать весь его язык. Исходный документ сохранён в specification.md. Позднее по вашей просьбе добавлены $?, дескрипторы, here-doc, here-string, история и Tab; отличия от базы описаны в EXTENSIONS.md.

Лексер отвечает «какие слова и знаки написаны?». Для `echo hello | tr a-z A-Z`: WORD echo, WORD hello, PIPE, WORD tr, WORD a-z, WORD A-Z, END. Парсер отвечает «как они связаны?»: PIPELINE с двумя SIMPLE. Ни лексер, ни парсер не выполняют tr. Исполнитель создаёт процессы и канал, а внешняя tr меняет регистр. jobs — слово для лексера и встроенная команда для исполнителя. exec.c — модуль исполнения; встроенной команды с именем exec здесь нет.

Общий путь: main → editor → lex → parse → execute → waitpid → освобождение памяти. История, Tab и неканонический режим относятся к редактору ввода.

## Как читать C

- `Type *p` хранит адрес; `*p` обращается к объекту, `&x` получает адрес x. `p->field` означает `(*p).field`.
- `char **argv` — массив указателей на строки. Последний указатель NULL; каждая строка отдельно заканчивается байтом '\0'.
- `const` запрещает изменение через этот указатель; `static` у функции ограничивает видимость текущим .c. Заголовки объявляют функции для других файлов.
- `size_t` хранит размер/индекс, `ssize_t` позволяет read/write вернуть -1, `pid_t` хранит PID.
- `!strcmp(a,b)` означает равенство строк: strcmp возвращает при равенстве 0. `!p` проверяет NULL, `!n` — ноль.
- `&&` и `||` в C вычисляют правую часть только при необходимости. `x ? a : b` выбирает одно значение; короткие случаи оставлены.
- `v[n++] = x` записывает по старому индексу n, потом увеличивает n. `sizeof(*p)` — размер объекта по указателю.
- `mem` использует calloc: новые байты нулевые. `resize` использует realloc: адрес может измениться, новые байты не обязаны быть нулевыми.
- errno объясняет ошибку после неудачного вызова. EINTR означает прерывание сигналом, часто вызов надо повторить.
- `return` завершает функцию, `break` — ближайший цикл/switch, `continue` — текущую итерацию. `goto finish` редактора ведёт к общему восстановлению терминала.
- `[[noreturn]]` в C23 означает, что функция не вернётся вызывающему коду: ребёнок либо заменён execve, либо завершён.

## plain, кавычки и обратная черта

plain хранит **как слово было написано**, а не выглядит ли результат простым. `abc` даёт plain=1. `'abc'`, `"abc"`, `a\bc`, `a"b"c` дают plain=0, хотя результат во всех случаях abc. После удаления кавычек один text уже не позволяет это различить.

В одинарных кавычках всё буквально: `echo 'a\b'` получает a, черту, b. Черта ничего не экранирует. Одинарную кавычку внутрь такой пары через черту не вставить: нужно закрыть пару.

Вне кавычек черта защищает следующий символ. `echo a\ b` получает один аргумент `a b`; `echo \|` печатает | без конвейера. Две черты дают одну буквальную. Черта перед настоящим переводом строки удаляет оба символа и продолжает команду.

В двойных кавычках пробел уже защищён. Черта снимается перед `"`, `\` и настоящим newline; расширение отдельно поддерживает `\$?` без подстановки. `echo "a\tb"` печатает a, черту, t, b, потому что буква t не является настоящей табуляцией. У echo здесь нет -e. `echo "a\"b"` получает a"b: внутренняя кавычка становится обычным символом.

Два уровня записи: в **исходнике C** `'\\'` обозначает один символ черты, `'\n'` — один настоящий перевод строки. В **терминале** вы вводите другой текст, который анализирует наш лексер.

Для $? одного plain недостаточно. В `echo '$?'"$?"` первое вхождение буквальное, второе активное: text=`$?$?`, mask=`0010`. Единица стоит у доллара второго вхождения. Подстановка происходит при исполнении, поэтому `false; echo $?` получает уже результат false.

## Redirect **r — почему два указателя

Поле `Redirect *redir` действительно есть в Node, см. parser.h.

```c
Redirect **r = &n->redir;
while(*r) {
    r = &(*r)->next;
}
*r = mem(sizeof(**r));
```

Первая строка берёт адрес поля, в котором лежит адрес первой записи. while проверяет, занят ли этот указатель. Следующая строка переходит к адресу поля next просмотренной записи. Найдя NULL, последняя строка записывает новый адрес именно в найденное поле. У пустого списка это n->redir, у непустого — последний next. `**r` имеет тип Redirect: выделяется одна структура. Так сохраняется порядок `>file 2>&1` без отдельной ветки для первого элемента.

## Все функции: порядок действий и код


### util.c: mem — строка 6

calloc выделяет n нулевых байтов. При неудаче perror и exit(1); иначе возвращается адрес. Поэтому новые структуры изначально имеют нулевые счётчики и NULL в указателях.

Исходник: [src/util.c](src/util.c). Номера слева — номера строк файла, не часть C.
```text
   6 | void *mem(size_t n) {
   7 | 	void *p = calloc(1, n);
   8 | 	if(!p) {
   9 | 		perror("mysh: memory");
  10 | 		exit(1);
  11 | 	}
  12 | 	return p;
  13 | }
```

### util.c: resize — строка 14

realloc меняет размер блока; NULL допустим для первого выделения. Результат проверяется через отдельный q. Вызывающий должен сохранить новый адрес, старый мог измениться.

Исходник: [src/util.c](src/util.c). Номера слева — номера строк файла, не часть C.
```text
  14 | void *resize(void *p, size_t n) {
  15 | 	void *q = realloc(p, n);
  16 | 	if(!q) {
  17 | 		perror("mysh: memory");
  18 | 		exit(1);
  19 | 	}
  20 | 	return q;
  21 | }
```

### util.c: copy — строка 22

К длине строки прибавляет байт для '\0', выделяет память и копирует вместе с окончанием. Полученную независимую строку позже освобождают.

Исходник: [src/util.c](src/util.c). Номера слева — номера строк файла, не часть C.
```text
  22 | char *copy(const char *s) {
  23 | 	size_t n = strlen(s) + 1;
  24 | 	char *p = mem(n);
  25 | 	memcpy(p, s, n);
  26 | 	return p;
  27 | }
```

### util.c: error — строка 28

Печатает место и сообщение в stderr. Программу не завершает: вызывающая функция сама решает, что делать дальше.

Исходник: [src/util.c](src/util.c). Номера слева — номера строк файла, не часть C.
```text
  28 | void error(const char *w, const char *m) {
  29 | 	fprintf(stderr, "mysh: %s: %s\n", w, m);
  30 | }
```

### util.c: syserror — строка 31

Преобразует текущий errno в текст через strerror, вызывает error, возвращает 1.

Исходник: [src/util.c](src/util.c). Номера слева — номера строк файла, не часть C.
```text
  31 | int syserror(const char *w) {
  32 | 	error(w, strerror(errno));
  33 | 	return 1;
  34 | }
```

### util.c: print_quoted — строка 36

Открывает кавычку, проходит строку и показывает управляющие символы видимыми последовательностями: newline становится двумя знаками \n. Закрывает кавычку. Это формат диагностики, не исполнение.

Исходник: [src/util.c](src/util.c). Номера слева — номера строк файла, не часть C.
```text
  36 | void print_quoted(const char *s) {
  37 | 	putchar('"');
  38 | 	for(; *s; s++) {
  39 | 		switch(*s) {
  40 | 		case '\n':
  41 | 			fputs("\\n", stdout);
  42 | 			break;
  43 | 		case '\t':
  44 | 			fputs("\\t", stdout);
  45 | 			break;
  46 | 		case '\r':
  47 | 			fputs("\\r", stdout);
  48 | 			break;
  49 | 		case '\\':
  50 | 			fputs("\\\\", stdout);
  51 | 			break;
  52 | 		case '"':
  53 | 			fputs("\\\"", stdout);
  54 | 			break;
  55 | 		default:
  56 | 			putchar((unsigned char)*s);
  57 | 			break;
  58 | 		}
  59 | 	}
  60 | 	putchar('"');
  61 | }
```

### lexer.c: add — строка 7

Расширяет массив на один Token, записывает тип, адрес текста, позицию и plain; остальные поля нулевые. Увеличивает n. Владение строкой передано Tokens.

Исходник: [src/lexer.c](src/lexer.c). Номера слева — номера строк файла, не часть C.
```text
   7 | static void add(Tokens *t, Kind k, char *s, size_t p, int plain) {
   8 | 	t->v = resize(t->v, (t->n + 1) * sizeof(*t->v));
   9 | 	t->v[t->n++] = (Token){.kind = k, .text = s, .pos = p, .plain = plain};
  10 | }
```

### lexer.c: fail — строка 11

Копирует сообщение и признак incomplete. main использует его, чтобы решить, нужно ли дочитать строку с приглашением продолжения.

Исходник: [src/lexer.c](src/lexer.c). Номера слева — номера строк файла, не часть C.
```text
  11 | static void fail(Tokens *t, const char *s, int incomplete) {
  12 | 	t->error = copy(s);
  13 | 	t->incomplete = incomplete;
  14 | }
```

### lexer.c: bodies — строка 17

1. Идёт по словам-разделителям here-doc в порядке появления, пропуская уже собранные тела.
2. begin хранит начало тела, line — начало очередной строки. Через *i меняется позиция внешнего лексера.
3. Сравнивает целую строку с разделителем по длине и байтам. Частичного совпадения недостаточно.
4. Копирует текст до разделителя в body; сам разделитель и его newline пропускает. Если не найден — incomplete, main добавит следующую строку и повторит разбор.

Исходник: [src/lexer.c](src/lexer.c). Номера слева — номера строк файла, не часть C.
```text
  17 | static void bodies(Tokens *t, const char *s, size_t *i) {
  18 | 	for(size_t j = 0; j < t->n && !t->error; j++) {
  19 | 		Token *w = &t->v[j];
  20 | 		if(!w->heredoc || w->body) {
  21 | 			continue;
  22 | 		}
  23 | 		size_t begin = *i;
  24 | 		int found = 0;
  25 | 		while(s[*i]) {
  26 | 			size_t line = *i;
  27 | 			while(s[*i] && s[*i] != '\n') {
  28 | 				(*i)++;
  29 | 			}
  30 | 			size_t length = *i - line;
  31 | 			if(length == strlen(w->text) && !memcmp(s + line, w->text, length)) {
  32 | 				w->body = mem(line - begin + 1);
  33 | 				memcpy(w->body, s + begin, line - begin);
  34 | 				if(s[*i] == '\n') {
  35 | 					(*i)++;
  36 | 				}
  37 | 				found = 1;
  38 | 				break;
  39 | 			}
  40 | 			if(s[*i] == '\n') {
  41 | 				(*i)++;
  42 | 			}
  43 | 		}
  44 | 		if(!found) {
  45 | 			fail(t, "unfinished here-document", 1);
  46 | 		}
  47 | 	}
  48 | }
```

### lexer.c: lex — строка 49

1. Обнуляет Tokens, запускает цикл до конца текста/первой ошибки. Пропускает пробелы, табуляцию и комментарий с # на границе слова.
2. start запоминает исходную позицию. По первому знаку определяет оператор, потом выбирает длинный вариант ||, &&, >>, <<, <<<, <&, >&. Запрещённые сочетания дают ошибку.
3. Добавляет оператор; после newline вызывает bodies, чтобы тело here-doc не стало командами.
4. Для слова выделяет b и маску status из '0'. i — индекс исходника, n — индекс результата без кавычек. plain помнит цитирование, digits — только цифры, active — было ли слово. Пустые кавычки создают аргумент, удалённый перенос сам по себе — нет.
5. В ветке кавычек q хранит открывающий знак. Одинарные копируют буквально. Двойные снимают разрешённое экранирование, отмечают активное $?. Закрывающий знак пропускается, в результат не входит.
6. Вне кавычек черта защищает следующий символ, настоящий newline удаляет. Оборванная черта/кавычка даёт incomplete.
7. Обычная ветка отмечает $?; другие неподдерживаемые подстановки/шаблоны отвергает. Обычный байт переносит в b.
8. Завершает b/status нулями. При ошибке или отсутствии слова освобождает буферы.
9. Только цифры непосредственно перед < или > становятся IO_NUMBER: `2>f` отличается от аргумента `2 >f`. Слово после << помечает heredoc.
10. Проверяет наличие всех тел here-doc и всегда добавляет END как явный конец массива.

Исходник: [src/lexer.c](src/lexer.c). Номера слева — номера строк файла, не часть C.
```text
  49 | Tokens lex(const char *s) {
  50 | 	Tokens t = {0};
  51 | 	size_t i = 0;
  52 | 	while(s[i] && !t.error) {
  53 | 		if(s[i] == ' ' || s[i] == '\t') {
  54 | 			i++;
  55 | 			continue;
  56 | 		}
  57 | 		if(s[i] == '#') {
  58 | 			while(s[i] && s[i] != '\n') {
  59 | 				i++;
  60 | 			}
  61 | 			continue;
  62 | 		}
  63 | 		size_t start = i;
  64 | 		char c = s[i];
  65 | 		Kind k = END;
  66 | 		if(c == '\n' || c == ';') {
  67 | 			k = SEMI;
  68 | 		} else if(c == '|') {
  69 | 			k = PIPE;
  70 | 		} else if(c == '&') {
  71 | 			k = AMP;
  72 | 		} else if(c == '(') {
  73 | 			k = LP;
  74 | 		} else if(c == ')') {
  75 | 			k = RP;
  76 | 		} else if(c == '<') {
  77 | 			k = IN;
  78 | 		} else if(c == '>') {
  79 | 			k = OUT;
  80 | 		}
  81 | 		if(k != END) {
  82 | 			i++;
  83 | 			if(c == '|' && s[i] == '|') {
  84 | 				k = OR;
  85 | 				i++;
  86 | 			} else if(c == '&' && s[i] == '&') {
  87 | 				k = AND;
  88 | 				i++;
  89 | 			} else if(c == '>' && s[i] == '>') {
  90 | 				k = APP;
  91 | 				i++;
  92 | 			} else if(c == '<' && s[i] == '<') {
  93 | 				k = HEREDOC;
  94 | 				i++;
  95 | 				if(s[i] == '<') {
  96 | 					k = HERESTRING;
  97 | 					i++;
  98 | 				}
  99 | 			} else if((c == '<' || c == '>') && s[i] == '&') {
 100 | 				if(c == '<') {
 101 | 					k = DUP_IN;
 102 | 				} else {
 103 | 					k = DUP_OUT;
 104 | 				}
 105 | 				i++;
 106 | 			}
 107 | 			if((c == '<' && (s[i] == '<' || s[i] == '>')) ||
 108 | 			   (c == '>' && (s[i] == '|' || s[i] == '&' || s[i] == '>')) ||
 109 | 			   (c == '&' && k == AMP && s[i] == '>')) {
 110 | 				fail(&t, "unsupported redirection", 0);
 111 | 				break;
 112 | 			}
 113 | 			char b[4] = {0};
 114 | 			memcpy(b, s + start, i - start);
 115 | 			add(&t, k, copy(b), start, 1);
 116 | 			if(c == '\n') {
 117 | 				bodies(&t, s, &i);
 118 | 			}
 119 | 			continue;
 120 | 		}
 121 | 		char *b = mem(strlen(s + i) + 1);
 122 | 		char *status = mem(strlen(s + i) + 1);
 123 | 		memset(status, '0', strlen(s + i));
 124 | 		size_t n = 0;
 125 | 		int plain = 1, digits = 1, active = 0;
 126 | 		while(s[i] && !strchr(" \t\n|&;()<>", s[i])) {
 127 | 			c = s[i++];
 128 | 			if(c == '#' && !active) {
 129 | 				while(s[i] && s[i] != '\n') {
 130 | 					i++;
 131 | 				}
 132 | 				break;
 133 | 			}
 134 | 			if(c == '\'' || c == '"') {
 135 | 				plain = 0;
 136 | 				digits = 0;
 137 | 				active = 1;
 138 | 				char q = c;
 139 | 				while(s[i] && s[i] != q) {
 140 | 					if(q == '"' && s[i] == '\\' && s[i + 1] == '$' && s[i + 2] == '?') {
 141 | 						i++;
 142 | 						b[n++] = s[i++];
 143 | 						b[n++] = s[i++];
 144 | 						continue;
 145 | 					}
 146 | 					if(q == '"' && s[i] == '$' && s[i + 1] == '?') {
 147 | 						status[n] = '1';
 148 | 					}
 149 | 					if(q == '"' && s[i] == '\\' &&
 150 | 					   (s[i + 1] == '"' || s[i + 1] == '\\' || s[i + 1] == '\n')) {
 151 | 						i++;
 152 | 						if(s[i] == '\n') {
 153 | 							i++;
 154 | 							continue;
 155 | 						}
 156 | 					}
 157 | 
 158 | 					b[n++] = s[i++];
 159 | 				}
 160 | 				if(t.error) {
 161 | 					break;
 162 | 				}
 163 | 				if(!s[i]) {
 164 | 					fail(&t, "unclosed quote", 1);
 165 | 					break;
 166 | 				}
 167 | 				i++;
 168 | 			} else if(c == '\\') {
 169 | 				plain = 0;
 170 | 				digits = 0;
 171 | 				if(!s[i]) {
 172 | 					fail(&t, "unfinished escape", 1);
 173 | 					break;
 174 | 				}
 175 | 				if(s[i] == '\n') {
 176 | 					i++;
 177 | 					if(!s[i]) {
 178 | 						fail(&t, "line continuation", 1);
 179 | 						break;
 180 | 					}
 181 | 				} else {
 182 | 					if(s[i] == '$' && s[i + 1] == '?') {
 183 | 						b[n++] = s[i++];
 184 | 						b[n++] = s[i++];
 185 | 						active = 1;
 186 | 						continue;
 187 | 					}
 188 | 					b[n++] = s[i++];
 189 | 					active = 1;
 190 | 				}
 191 | 			} else {
 192 | 				if(c == '$' && s[i] == '?') {
 193 | 					status[n] = '1';
 194 | 					b[n++] = c;
 195 | 					b[n++] = s[i++];
 196 | 					active = 1;
 197 | 					digits = 0;
 198 | 					continue;
 199 | 				}
 200 | 				if(strchr("$`*?[]{}", c) || (c == '~' && !active)) {
 201 | 					fail(&t, "unsupported expansion or grouping", 0);
 202 | 					break;
 203 | 				}
 204 | 				if(!isdigit((unsigned char)c)) {
 205 | 					digits = 0;
 206 | 				}
 207 | 				b[n++] = c;
 208 | 				active = 1;
 209 | 			}
 210 | 		}
 211 | 		b[n] = 0;
 212 | 		status[n] = 0;
 213 | 		if(t.error || !active) {
 214 | 			free(b);
 215 | 			free(status);
 216 | 		} else {
 217 | 			Kind word_kind = WORD;
 218 | 			if(digits && n && (s[i] == '<' || s[i] == '>')) {
 219 | 				word_kind = IO_NUMBER;
 220 | 			}
 221 | 			int hd = t.n && t.v[t.n - 1].kind == HEREDOC;
 222 | 			add(&t, word_kind, b, start, plain);
 223 | 			t.v[t.n - 1].status = status;
 224 | 			t.v[t.n - 1].heredoc = hd && word_kind == WORD;
 225 | 		}
 226 | 	}
 227 | 	if(!t.error) {
 228 | 		for(size_t j = 0; j < t.n; j++) {
 229 | 			if(t.v[j].heredoc && !t.v[j].body) {
 230 | 				fail(&t, "unfinished here-document", 1);
 231 | 				break;
 232 | 			}
 233 | 		}
 234 | 	}
 235 | 	add(&t, END, copy(""), i, 1);
 236 | 	return t;
 237 | }
```

### lexer.c: tokens_free — строка 238

Освобождает у каждого токена text, status и body, затем массив и error. Обнуляет Tokens, чтобы старые адреса больше не использовались.

Исходник: [src/lexer.c](src/lexer.c). Номера слева — номера строк файла, не часть C.
```text
 238 | void tokens_free(Tokens *t) {
 239 | 	for(size_t i = 0; i < t->n; i++) {
 240 | 		free(t->v[i].text);
 241 | 		free(t->v[i].status);
 242 | 		free(t->v[i].body);
 243 | 	}
 244 | 	free(t->v);
 245 | 	free(t->error);
 246 | 	*t = (Tokens){0};
 247 | }
```

### lexer.c: tokens_dump — строка 248

Печатает позицию, тип, текст; активную маску и тело — при наличии. Ничего не запускает.

Исходник: [src/lexer.c](src/lexer.c). Номера слева — номера строк файла, не часть C.
```text
 248 | void tokens_dump(const Tokens *t) {
 249 | 	const char *names[] = {"WORD",		"PIPE",	  "AMP",	 "SEMI",	"AND",		 "OR",
 250 | 						   "LP",		"RP",	  "IN",		 "OUT",		"APP",		 "END",
 251 | 						   "IO_NUMBER", "DUP_IN", "DUP_OUT", "HEREDOC", "HERESTRING"};
 252 | 	for(size_t i = 0; i < t->n; i++) {
 253 | 		printf("%zu %s ", t->v[i].pos, names[t->v[i].kind]);
 254 | 		print_quoted(t->v[i].text);
 255 | 		if(t->v[i].status && strchr(t->v[i].status, '1')) {
 256 | 			fputs(" STATUS_MASK=", stdout);
 257 | 			print_quoted(t->v[i].status);
 258 | 		}
 259 | 		if(t->v[i].body) {
 260 | 			fputs(" BODY=", stdout);
 261 | 			print_quoted(t->v[i].body);
 262 | 		}
 263 | 		putchar('\n');
 264 | 	}
 265 | }
```

### parser.c: peek — строка 13

Возвращает тип текущего токена по Parser.i, не меняя индекс.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
  13 | static Kind peek(Parser *p) {
  14 | 	return p->t->v[p->i].kind;
  15 | }
```

### parser.c: bad — строка 16

Сохраняет только первую ошибку. snprintf формирует байтовую позицию, затем выделяется строка под префикс и сообщение.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
  16 | static void bad(Parser *p, const char *m) {
  17 | 	if(!p->err) {
  18 | 		char prefix[64];
  19 | 		snprintf(prefix, sizeof(prefix), "byte %zu: ", p->t->v[p->i].pos);
  20 | 		p->err = mem(strlen(prefix) + strlen(m) + 1);
  21 | 		strcpy(p->err, prefix);
  22 | 		strcat(p->err, m);
  23 | 	}
  24 | }
```

### parser.c: newnode — строка 25

Выделяет обнулённый Node и записывает kind, left, right. Аргументов и перенаправлений пока нет.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
  25 | static Node *newnode(NodeKind k, Node *a, Node *b) {
  26 | 	Node *n = mem(sizeof(*n));
  27 | 	n->kind = k;
  28 | 	n->left = a;
  29 | 	n->right = b;
  30 | 	return n;
  31 | }
```

### parser.c: descriptor — строка 33

Пустое слово отвергается. Цикл проверяет цифры и переполнение **до** n*10+цифра. Результат записывается через value; 1 — успех, 0 — ошибка.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
  33 | static int descriptor(const char *s, int *value) {
  34 | 	if(!*s) {
  35 | 		return 0;
  36 | 	}
  37 | 	int n = 0;
  38 | 	for(; *s; s++) {
  39 | 		if(*s < '0' || *s > '9' || n > (INT_MAX - (*s - '0')) / 10) {
  40 | 			return 0;
  41 | 		}
  42 | 		n = n * 10 + (*s - '0');
  43 | 	}
  44 | 	*value = n;
  45 | 	return 1;
  46 | }
```

### parser.c: redirect — строка 47

1. Забирает необязательный IO_NUMBER и проверяет его. Затем проверяет вид операции; 0 означает «перенаправления здесь нет».
2. После оператора требует WORD. Для <&/>& допустимы номер или '-'. Сетевые /dev/tcp и /dev/udp отвергаются.
3. Через Redirect ** находит конец списка, создаёт запись и копирует операнд.
4. Явный fd сохраняется; без него входные операции получают 0, выходные — 1. Копируется маска статуса.
5. Для << копирует body и переносит plain в expand_body: цитированный разделитель запрещает раскрытие тела. Возврат 1 говорит о встреченной конструкции; ошибку проверяют отдельно в p->err.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
  47 | static int redirect(Parser *p, Node *n) {
  48 | 	int fd = -1, explicit_fd = 0;
  49 | 	if(peek(p) == IO_NUMBER) {
  50 | 		explicit_fd = 1;
  51 | 		if(!descriptor(p->t->v[p->i].text, &fd)) {
  52 | 			bad(p, "invalid file descriptor");
  53 | 			return 1;
  54 | 		}
  55 | 		p->i++;
  56 | 	}
  57 | 	Kind k = peek(p);
  58 | 	if(k != IN && k != OUT && k != APP && k != DUP_IN && k != DUP_OUT && k != HEREDOC &&
  59 | 	   k != HERESTRING) {
  60 | 		return 0;
  61 | 	}
  62 | 	p->i++;
  63 | 	if(peek(p) != WORD) {
  64 | 		bad(p, "expected redirection filename");
  65 | 		return 1;
  66 | 	}
  67 | 	const Token *word = &p->t->v[p->i++];
  68 | 	const char *s = word->text;
  69 | 	int target;
  70 | 	if((k == DUP_IN || k == DUP_OUT) && strcmp(s, "-") && !descriptor(s, &target)) {
  71 | 		bad(p, "expected descriptor number or '-' after duplication");
  72 | 		return 1;
  73 | 	}
  74 | 	if((k == IN || k == OUT || k == APP) &&
  75 | 	   (!strncmp(s, "/dev/tcp/", 9) || !strncmp(s, "/dev/udp/", 9))) {
  76 | 		bad(p, "network redirections are unsupported");
  77 | 	}
  78 | 	// идем до свободного next и добавляем перенаправление в конец
  79 | 	Redirect **r = &n->redir;
  80 | 	while(*r) {
  81 | 		r = &(*r)->next;
  82 | 	}
  83 | 	*r = mem(sizeof(**r));
  84 | 	(*r)->kind = k;
  85 | 	(*r)->path = copy(s);
  86 | 	if(explicit_fd) {
  87 | 		(*r)->fd = fd;
  88 | 	} else if(k == IN || k == DUP_IN || k == HEREDOC || k == HERESTRING) {
  89 | 		(*r)->fd = 0;
  90 | 	} else {
  91 | 		(*r)->fd = 1;
  92 | 	}
  93 | 	(*r)->explicit_fd = explicit_fd;
  94 | 	(*r)->status = copy(word->status ? word->status : "");
  95 | 	if(k == HEREDOC) {
  96 | 		if(!word->body) {
  97 | 			bad(p, "missing here-document body");
  98 | 		} else {
  99 | 			(*r)->body = copy(word->body);
 100 | 		}
 101 | 		(*r)->expand_body = word->plain;
 102 | 	}
 103 | 	return 1;
 104 | }
```

### parser.c: reserved — строка 105

Ищет неподдерживаемое ключевое слово. Затем проверяет присваивание вида имя=значение: имя начинается буквой/_ и продолжается буквами/цифрами/_. Вызывается для первого plain-слова команды.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
 105 | static int reserved(const char *s) {
 106 | 	const char *words[] = {"if",	"then",		"else", "elif",	  "fi",	 "while",
 107 | 						   "until", "do",		"done", "for",	  "in",	 "case",
 108 | 						   "esac",	"function", "!",	"export", "set", "unset",
 109 | 						   "alias", "unalias",	"trap", NULL};
 110 | 	for(int i = 0; words[i]; i++) {
 111 | 		if(!strcmp(s, words[i])) {
 112 | 			return 1;
 113 | 		}
 114 | 	}
 115 | 	const char *eq = strchr(s, '=');
 116 | 	if(eq && eq > s) {
 117 | 		int valid = isalpha((unsigned char)*s) || *s == '_';
 118 | 		for(const char *q = s + 1; q < eq; q++) {
 119 | 			valid = valid && (isalnum((unsigned char)*q) || *q == '_');
 120 | 		}
 121 | 		if(valid) {
 122 | 			return 1;
 123 | 		}
 124 | 	}
 125 | 	return 0;
 126 | }
```

### parser.c: command — строка 127

1. '(' запускает рекурсивный list внутри SUB, затем требуется ')' и допускаются перенаправления после неё.
2. Иначе создаёт SIMPLE. В цикле сначала пробует redirect, потом забирает WORD.
3. Первое plain-слово проверяет reserved; расширяет argv/arg_status, копирует слово/маску, увеличивает argc и ставит NULL в конце argv.
4. Пустая простая команда, включая одно `>file`, считается ошибкой этой грамматики.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
 127 | static Node *command(Parser *p) {
 128 | 	Node *n;
 129 | 	if(peek(p) == LP) {
 130 | 		p->i++;
 131 | 		n = newnode(SUB, list(p), NULL);
 132 | 		if(peek(p) != RP) {
 133 | 			bad(p, "expected closing parenthesis");
 134 | 		} else {
 135 | 			p->i++;
 136 | 		}
 137 | 		while(!p->err && redirect(p, n)) {
 138 | 		}
 139 | 	} else {
 140 | 		n = newnode(SIMPLE, NULL, NULL);
 141 | 		while(!p->err) {
 142 | 			if(redirect(p, n)) {
 143 | 				continue;
 144 | 			}
 145 | 			if(peek(p) != WORD) {
 146 | 				break;
 147 | 			}
 148 | 			Token t = p->t->v[p->i++];
 149 | 			if(!n->argc && t.plain && reserved(t.text)) {
 150 | 				bad(p, "unsupported shell construction");
 151 | 			}
 152 | 			n->argv = resize(n->argv, (n->argc + 2) * sizeof(char *));
 153 | 			n->arg_status = resize(n->arg_status, (n->argc + 1) * sizeof(char *));
 154 | 			n->arg_status[n->argc] = copy(t.status ? t.status : "");
 155 | 			n->argv[n->argc++] = copy(t.text);
 156 | 			n->argv[n->argc] = NULL;
 157 | 		}
 158 | 		if(!n->argc) {
 159 | 			bad(p, "expected command");
 160 | 		}
 161 | 	}
 162 | 	return n;
 163 | }
```

### parser.c: pipeline — строка 164

Разбирает command. Для каждого | читает следующую command и создаёт PIPELINE со старым деревом слева. Сохраняет порядок стадий.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
 164 | static Node *pipeline(Parser *p) {
 165 | 	Node *n = command(p);
 166 | 	while(!p->err && peek(p) == PIPE) {
 167 | 		p->i++;
 168 | 		n = newnode(PIPELINE, n, command(p));
 169 | 	}
 170 | 	return n;
 171 | }
```

### parser.c: andor — строка 172

Разбирает pipeline, затем для каждого &&/|| добавляет правый pipeline в BOTH/EITHER. Операторы равноприоритетны и группируются слева направо — иначе, чем && и || в C.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
 172 | static Node *andor(Parser *p) {
 173 | 	Node *n = pipeline(p);
 174 | 	while(!p->err && (peek(p) == AND || peek(p) == OR)) {
 175 | 		Kind k = peek(p);
 176 | 		p->i++;
 177 | 		Node *right = pipeline(p);
 178 | 		if(k == AND) {
 179 | 			n = newnode(BOTH, n, right);
 180 | 		} else {
 181 | 			n = newnode(EITHER, n, right);
 182 | 		}
 183 | 	}
 184 | 	return n;
 185 | }
```

### parser.c: list — строка 186

Пропускает начальные newline, читает andor. При & оборачивает только текущий item в BACKGROUND. Присоединяет item к result через SEQUENCE. END или ')' завершают список; иначе читает следующий item. В конце возвращает одиночный элемент или соединение с накопленным деревом.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
 186 | static Node *list(Parser *p) {
 187 | 	Node *result = NULL;
 188 | 	while(peek(p) == SEMI && !strcmp(p->t->v[p->i].text, "\n")) {
 189 | 		p->i++;
 190 | 	}
 191 | 	Node *item = andor(p);
 192 | 	while(!p->err && (peek(p) == SEMI || peek(p) == AMP)) {
 193 | 		Kind k = peek(p);
 194 | 		p->i++;
 195 | 		if(k == AMP) {
 196 | 			item = newnode(BACKGROUND, item, NULL);
 197 | 		}
 198 | 		if(result != NULL) {
 199 | 			result = newnode(SEQUENCE, result, item);
 200 | 		} else {
 201 | 			result = item;
 202 | 		}
 203 | 		item = NULL;
 204 | 		while(peek(p) == SEMI && !strcmp(p->t->v[p->i].text, "\n")) {
 205 | 			p->i++;
 206 | 		}
 207 | 		if(peek(p) == END || peek(p) == RP) {
 208 | 			break;
 209 | 		}
 210 | 		item = andor(p);
 211 | 	}
 212 | 	if(item == NULL) {
 213 | 		return result;
 214 | 	}
 215 | 	if(result == NULL) {
 216 | 		return item;
 217 | 	}
 218 | 	return newnode(SEQUENCE, result, item);
 219 | }
```

### parser.c: parse — строка 220

Создаёт Parser с индексом 0. Пропускает newline, разбирает непустой список и требует END. Возвращает ошибку через char **err; частичное дерево при ошибке освобождает. Пустой ввод без ошибки возвращает NULL.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
 220 | Node *parse(const Tokens *t, char **err) {
 221 | 	Parser p = {t, 0, NULL};
 222 | 	Node *n = NULL;
 223 | 	while(peek(&p) == SEMI && !strcmp(t->v[p.i].text, "\n")) {
 224 | 		p.i++;
 225 | 	}
 226 | 	if(peek(&p) != END) {
 227 | 		n = list(&p);
 228 | 	}
 229 | 	if(!p.err && peek(&p) != END) {
 230 | 		bad(&p, "unexpected token");
 231 | 	}
 232 | 	*err = p.err;
 233 | 	if(p.err) {
 234 | 		node_free(n);
 235 | 		return NULL;
 236 | 	}
 237 | 	return n;
 238 | }
```

### parser.c: node_free — строка 239

NULL пропускает. Рекурсивно удаляет потомков, все строки аргументов/масок и массивы. У Redirect сохраняет next до освобождения текущей записи, освобождает её строки/тело. Последним удаляет Node.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
 239 | void node_free(Node *n) {
 240 | 	if(!n) {
 241 | 		return;
 242 | 	}
 243 | 	node_free(n->left);
 244 | 	node_free(n->right);
 245 | 	for(size_t i = 0; i < n->argc; i++) {
 246 | 		free(n->argv[i]);
 247 | 		free(n->arg_status[i]);
 248 | 	}
 249 | 	free(n->argv);
 250 | 	free(n->arg_status);
 251 | 	Redirect *r = n->redir;
 252 | 	while(r) {
 253 | 		Redirect *next = r->next;
 254 | 		free(r->path);
 255 | 		free(r->status);
 256 | 		free(r->body);
 257 | 		free(r);
 258 | 		r = next;
 259 | 	}
 260 | 	free(n);
 261 | }
```

### parser.c: redirect_name — строка 262

Switch сопоставляет Kind знаку перенаправления. Используется в выводе дерева и подписи jobs вместо двух одинаковых длинных цепочек условий.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
 262 | static const char *redirect_name(Kind kind) {
 263 | 	switch(kind) {
 264 | 	case IN:
 265 | 		return "<";
 266 | 	case OUT:
 267 | 		return ">";
 268 | 	case APP:
 269 | 		return ">>";
 270 | 	case DUP_IN:
 271 | 		return "<&";
 272 | 	case DUP_OUT:
 273 | 		return ">&";
 274 | 	case HEREDOC:
 275 | 		return "<<";
 276 | 	case HERESTRING:
 277 | 		return "<<<";
 278 | 	default:
 279 | 		return "?";
 280 | 	}
 281 | }
```

### parser.c: node_dump — строка 282

Печатает тип и аргументы с отступом d, затем перенаправления, номера fd, маски и тела. Рекурсивно выводит потомков с отступом d+2. Это диагностика AST.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
 282 | void node_dump(const Node *n, int d) {
 283 | 	if(!n) {
 284 | 		return;
 285 | 	}
 286 | 	const char *names[] = {"SIMPLE", "SUBSHELL", "PIPE", "AND", "OR", "LIST", "BACKGROUND"};
 287 | 	printf("%*s%s", d, "", names[n->kind]);
 288 | 	for(size_t i = 0; i < n->argc; i++) {
 289 | 		fputs(" [", stdout);
 290 | 		print_quoted(n->argv[i]);
 291 | 		putchar(']');
 292 | 		if(strchr(n->arg_status[i], '1')) {
 293 | 			fputs(" STATUS_MASK=", stdout);
 294 | 			print_quoted(n->arg_status[i]);
 295 | 		}
 296 | 	}
 297 | 	puts("");
 298 | 	for(Redirect *r = n->redir; r; r = r->next) {
 299 | 		const char *op = redirect_name(r->kind);
 300 | 		printf("%*s", d + 2, "");
 301 | 		if(r->explicit_fd) {
 302 | 			printf("%d", r->fd);
 303 | 		}
 304 | 		printf("%s ", op);
 305 | 		print_quoted(r->path);
 306 | 		if(strchr(r->status, '1') && r->kind != HEREDOC) {
 307 | 			fputs(" STATUS_MASK=", stdout);
 308 | 			print_quoted(r->status);
 309 | 		}
 310 | 		if(r->kind == HEREDOC) {
 311 | 			printf(" EXPAND_BODY=%d BODY=", r->expand_body);
 312 | 			print_quoted(r->body ? r->body : "");
 313 | 		}
 314 | 		putchar('\n');
 315 | 	}
 316 | 	node_dump(n->left, d + 2);
 317 | 	node_dump(n->right, d + 2);
 318 | }
```

### parser.c: append — строка 319

Считает длины, расширяет первую строку, копирует вторую вместе с нулём в конец. char ** позволяет вернуть изменившийся адрес.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
 319 | static void append(char **s, const char *v) {
 320 | 	size_t a = strlen(*s), b = strlen(v);
 321 | 	*s = resize(*s, a + b + 1);
 322 | 	memcpy(*s + a, v, b + 1);
 323 | }
```

### parser.c: append_word — строка 324

Безопасное слово дописывает прямо. Иначе окружает одинарными кавычками; внутреннюю кавычку кодирует как закрытие пары, защищённая кавычка, открытие пары. Строка служит подписью, а не передаётся другому shell.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
 324 | static void append_word(char **s, const char *word) {
 325 | 	if(*word && !strpbrk(word, " \t\n|&;()<>'\"\\$`*?[]{}~#")) {
 326 | 		append(s, word);
 327 | 		return;
 328 | 	}
 329 | 	append(s, "'");
 330 | 	for(const char *p = word; *p; p++) {
 331 | 		if(*p == '\'') {
 332 | 			append(s, "'\\''");
 333 | 		} else {
 334 | 			char byte[2] = {*p, 0};
 335 | 			append(s, byte);
 336 | 		}
 337 | 	}
 338 | 	append(s, "'");
 339 | }
```

### parser.c: node_label — строка 340

SIMPLE превращает в слова с пробелами. Для составного узла рекурсивно получает подписи: SUB — скобки, BACKGROUND — &, остальные — нужный бинарный знак. Добавляет перенаправления в исходном порядке. Временные строки освобождает; результат принадлежит вызывающему.

Исходник: [src/parser.c](src/parser.c). Номера слева — номера строк файла, не часть C.
```text
 340 | char *node_label(const Node *n) {
 341 | 	char *s = copy("");
 342 | 	if(!n) {
 343 | 		return s;
 344 | 	}
 345 | 	if(n->kind == SIMPLE) {
 346 | 		for(size_t i = 0; i < n->argc; i++) {
 347 | 			if(i) {
 348 | 				append(&s, " ");
 349 | 			}
 350 | 			append_word(&s, n->argv[i]);
 351 | 		}
 352 | 	} else {
 353 | 		char *a = node_label(n->left);
 354 | 		if(n->kind == SUB) {
 355 | 			append(&s, "(");
 356 | 		}
 357 | 		append(&s, a);
 358 | 		free(a);
 359 | 		if(n->kind == SUB) {
 360 | 			append(&s, ")");
 361 | 		} else if(n->kind == BACKGROUND) {
 362 | 			append(&s, " &");
 363 | 		} else {
 364 | 			const char *op = "; ";
 365 | 			if(n->kind == PIPELINE) {
 366 | 				op = " | ";
 367 | 			} else if(n->kind == BOTH) {
 368 | 				op = " && ";
 369 | 			} else if(n->kind == EITHER) {
 370 | 				op = " || ";
 371 | 			}
 372 | 			append(&s, op);
 373 | 			char *b = node_label(n->right);
 374 | 			append(&s, b);
 375 | 			free(b);
 376 | 		}
 377 | 	}
 378 | 	for(Redirect *r = n->redir; r; r = r->next) {
 379 | 		append(&s, " ");
 380 | 		if(r->explicit_fd) {
 381 | 			char number[32];
 382 | 			snprintf(number, sizeof(number), "%d", r->fd);
 383 | 			append(&s, number);
 384 | 		}
 385 | 		const char *op = redirect_name(r->kind);
 386 | 		append(&s, op);
 387 | 		append(&s, " ");
 388 | 		append_word(&s, r->path);
 389 | 	}
 390 | 	return s;
 391 | }
```

### expand.c: expand_status — строка 7

Переводит status в число-строку, выделяет выход с запасом. При единице маски и паре $? копирует число и пропускает '?'; остальные байты переносит буквально. Окончание уже нулевое из calloc. AST не меняется.

Исходник: [src/expand.c](src/expand.c). Номера слева — номера строк файла, не часть C.
```text
   7 | char *expand_status(const char *text, const char *mask, int status) {
   8 | 	char number[32];
   9 | 	snprintf(number, sizeof(number), "%d", status);
  10 | 	size_t length = strlen(text), digits = strlen(number), used = 0;
  11 | 	char *out = mem(length * (digits + 1) + 1);
  12 | 	for(size_t i = 0; i < length; i++) {
  13 | 		if(mask && mask[i] == '1' && text[i] == '$' && text[i + 1] == '?') {
  14 | 			memcpy(out + used, number, digits);
  15 | 			used += digits;
  16 | 			i++;
  17 | 		} else {
  18 | 			out[used++] = text[i];
  19 | 		}
  20 | 	}
  21 | 	return out;
  22 | }
```

### expand.c: expand_body — строка 23

Создаёт текст/маску тела here-doc: снимает разрешённые черты, удаляет защищённые newline, отмечает незащищённые $?. Вызывает expand_status и освобождает промежуточные буферы.

Исходник: [src/expand.c](src/expand.c). Номера слева — номера строк файла, не часть C.
```text
  23 | char *expand_body(const char *text, int status) {
  24 | 	size_t length = strlen(text), used = 0;
  25 | 	char *plain = mem(length + 1), *mask = mem(length + 1);
  26 | 	memset(mask, '0', length);
  27 | 	for(size_t i = 0; i < length; i++) {
  28 | 		if(text[i] == '\\' && strchr("\\$`\n", text[i + 1]) && text[i + 1]) {
  29 | 			i++;
  30 | 			if(text[i] != '\n') {
  31 | 				plain[used++] = text[i];
  32 | 			}
  33 | 		} else {
  34 | 			if(text[i] == '$' && text[i + 1] == '?') {
  35 | 				mask[used] = '1';
  36 | 			}
  37 | 			plain[used++] = text[i];
  38 | 		}
  39 | 	}
  40 | 	char *out = expand_status(plain, mask, status);
  41 | 	free(plain);
  42 | 	free(mask);
  43 | 	return out;
  44 | }
```

### exec.c: child_finish — строка 16

Сбрасывает stdio, при ошибке задаёт 1. Уничтожает задания дочернего контекста, вызывает _exit. Ребёнок не возвращается в главный цикл родителя.

Исходник: [src/exec.c](src/exec.c). Номера слева — номера строк файла, не часть C.
```text
  16 | [[noreturn]] static void child_finish(Shell *sh, int result) {
  17 | 	if(fflush(NULL) == EOF) {
  18 | 		result = 1;
  19 | 	}
  20 | 	jobs_destroy(&sh->jobs, 1);
  21 | 	_exit(result);
  22 | }
```

### exec.c: arguments — строка 23

Выделяет argc+1 указателей, раскрывает каждый аргумент по его маске и текущему status. Последний указатель остаётся NULL благодаря calloc.

Исходник: [src/exec.c](src/exec.c). Номера слева — номера строк файла, не часть C.
```text
  23 | static char **arguments(const Node *n, int status) {
  24 | 	char **a = mem((n->argc + 1) * sizeof(*a));
  25 | 	for(size_t i = 0; i < n->argc; i++) {
  26 | 		a[i] = expand_status(n->argv[i], n->arg_status[i], status);
  27 | 	}
  28 | 	return a;
  29 | }
```

### exec.c: arguments_free — строка 30

Освобождает строки до NULL и сам массив. Это отдельные строки исполнения, не аргументы исходного дерева.

Исходник: [src/exec.c](src/exec.c). Номера слева — номера строк файла, не часть C.
```text
  30 | static void arguments_free(char **a) {
  31 | 	for(size_t i = 0; a[i]; i++) {
  32 | 		free(a[i]);
  33 | 	}
  34 | 	free(a);
  35 | }
```

### exec.c: external — строка 37

1. Имя с '/' пробует непосредственно через execve. Успех заменяет программу в текущем процессе и не возвращается.
2. Иначе разбивает PATH по ':'; незаданный PATH заменяет /bin:/usr/bin, пустой участок означает текущий каталог.
3. Строит путь и пробует execve. ENOENT/ENOTDIR позволяют искать дальше; EACCES запоминается; прочие ошибки прерывают поиск.
4. При неудаче сообщает ошибку и выходит с 127 (не найдено) или 126 (не исполнимо). Не передаёт неизвестный текст в /bin/sh.

Исходник: [src/exec.c](src/exec.c). Номера слева — номера строк файла, не часть C.
```text
  37 | [[noreturn]] static void external(char **a) {
  38 | 	extern char **environ;
  39 | 	if(strchr(a[0], '/')) {
  40 | 		execve(a[0], a, environ);
  41 | 		int e = errno;
  42 | 		syserror(a[0]);
  43 | 		_exit(e == ENOENT || e == ENOTDIR ? 127 : 126);
  44 | 	}
  45 | 	const char *path = getenv("PATH");
  46 | 	if(!path) {
  47 | 		path = "/bin:/usr/bin";
  48 | 	}
  49 | 	int saved = ENOENT;
  50 | 	const char *p = path;
  51 | 	for(;;) {
  52 | 		const char *end = strchr(p, ':');
  53 | 		size_t n = end ? (size_t)(end - p) : strlen(p);
  54 | 		char *file = mem(n + strlen(a[0]) + 3);
  55 | 		if(n) {
  56 | 			memcpy(file, p, n);
  57 | 			file[n] = '/';
  58 | 			strcpy(file + n + 1, a[0]);
  59 | 		} else {
  60 | 			strcpy(file, a[0]);
  61 | 		}
  62 | 		execve(file, a, environ);
  63 | 		int e = errno;
  64 | 		free(file);
  65 | 		if(e != ENOENT && e != ENOTDIR) {
  66 | 			saved = e;
  67 | 			if(e != EACCES) {
  68 | 				break;
  69 | 			}
  70 | 		}
  71 | 		if(!end) {
  72 | 			break;
  73 | 		}
  74 | 		p = end + 1;
  75 | 	}
  76 | 	errno = saved;
  77 | 	syserror(a[0]);
  78 | 	_exit(saved == ENOENT || saved == ENOTDIR ? 127 : 126);
  79 | }
```

### exec.c: flatten — строка 80

Рекурсивно раскрывает только PIPELINE слева направо в массив стадий. Остальные узлы кладёт как отдельные элементы. Тройной указатель меняет адрес массива указателей у вызывающего, сами узлы не копируются.

Исходник: [src/exec.c](src/exec.c). Номера слева — номера строк файла, не часть C.
```text
  80 | static void flatten(const Node *n, const Node ***v, size_t *count) {
  81 | 	if(n->kind == PIPELINE) {
  82 | 		flatten(n->left, v, count);
  83 | 		flatten(n->right, v, count);
  84 | 	} else {
  85 | 		*v = resize((void *)*v, (*count + 1) * sizeof(**v));
  86 | 		(*v)[(*count)++] = n;
  87 | 	}
  88 | }
```

### exec.c: group_set — строка 89

Вызывает setpgid. EACCES/ESRCH допускаются из-за гонки с exec/завершением; прочие ошибки возвращают неудачу.

Исходник: [src/exec.c](src/exec.c). Номера слева — номера строк файла, не часть C.
```text
  89 | static int group_set(pid_t pid, pid_t group) {
  90 | 	if(setpgid(pid, group) < 0 && errno != EACCES && errno != ESRCH) {
  91 | 		return syserror("setpgid");
  92 | 	}
  93 | 	return 0;
  94 | }
```

### exec.c: launch — строка 96

1. Получает стадии и подпись, создаёт Job. Отдельный barrier pipe нужен для синхронизации, а не передачи вывода команд.
2. previous=-1 означает отсутствие входа от предыдущей стадии. Сбрасывает stdio до fork, чтобы буфер не напечатался дважды.
3. Цикл создаёт next, если есть следующая стадия, затем fork: -1 ошибка, 0 ребёнок, положительное — PID в родителе.
4. Ребёнок выбирает группу: унаследованную для вложенного исполнения, уже созданную группу задания либо свой PID. Сбрасывает действия сигналов.
5. Закрывает свою копию writer барьера, читает reader до EOF. Пока родитель держит writer, ребёнок ждёт.
6. dup2(previous,0) подключает вход; первая фоновая команда без терминала читает /dev/null. dup2(next[1],1) подключает выход. Все лишние концы закрываются.
7. Удаляет копию таблицы родителя без завершения его заданий, создаёт пустую свою таблицу. Перенаправления применяет **после** pipe: `echo hi >f | cat` пишет hi в f.
8. SIMPLE выполняется как builtin/external; SUB рекурсивно исполняет тело. Все пути ребёнка заканчиваются execve или child_finish.
9. Родитель сохраняет PID, тоже устанавливает PGID, закрывает ненужные концы, хранит только следующий reader. Внутри цикла не ждёт: иначе pipe мог бы заполниться до создания читателя.
10. После всех стадий передаёт терминал foreground-группе и закрывает writer барьера, выпуская детей. При ошибке завершает/собирает уже созданных детей.
11. Фон печатает номер/PGID и возвращает 0; foreground вызывает jobs_wait для всего задания.

Исходник: [src/exec.c](src/exec.c). Номера слева — номера строк файла, не часть C.
```text
  96 | static int launch(Shell *sh, const Node *n, int background) {
  97 | 	const Node **parts = NULL;
  98 | 	size_t count = 0;
  99 | 	flatten(n, &parts, &count);
 100 | 	char *label = node_label(n);
 101 | 	if(background) {
 102 | 		size_t len = strlen(label);
 103 | 		label = resize(label, len + 3);
 104 | 		memcpy(label + len, " &", 3);
 105 | 	}
 106 | 	Job *job = jobs_add(&sh->jobs, label, background);
 107 | 	free(label);
 108 | 	int barrier[2];
 109 | 	if(pipe(barrier) < 0) {
 110 | 		free(parts);
 111 | 		jobs_remove(&sh->jobs, job);
 112 | 		return syserror("pipe");
 113 | 	}
 114 | 	int previous = -1, failed = 0;
 115 | 	if(fflush(NULL) == EOF) {
 116 | 		syserror("flush");
 117 | 		failed = 1;
 118 | 	}
 119 | 	for(size_t i = 0; i < count && !failed; i++) {
 120 | 		int next[2] = {-1, -1};
 121 | 		if(i + 1 < count && pipe(next) < 0) {
 122 | 			syserror("pipe");
 123 | 			failed = 1;
 124 | 			break;
 125 | 		}
 126 | 		pid_t pid = fork();
 127 | 		if(pid < 0) {
 128 | 			syserror("fork");
 129 | 			fd_close(next[0]);
 130 | 			fd_close(next[1]);
 131 | 			failed = 1;
 132 | 			break;
 133 | 		}
 134 | 		if(pid == 0) {
 135 | 			pid_t group;
 136 | 			if(sh->group != 0) {
 137 | 				group = sh->group;
 138 | 			} else if(job->pgid != 0) {
 139 | 				group = job->pgid;
 140 | 			} else {
 141 | 				group = getpid();
 142 | 			}
 143 | 			if(group_set(0, group) || signals_child()) {
 144 | 				_exit(126);
 145 | 			}
 146 | 			// ребенок только читает барьер, свой пишущий конец закрывает
 147 | 			fd_close(barrier[1]);
 148 | 			char byte;
 149 | 			ssize_t r;
 150 | 			do {
 151 | 				r = read(barrier[0], &byte, 1);
 152 | 			} while(r < 0 && errno == EINTR);
 153 | 			if(r < 0) {
 154 | 				syserror("read");
 155 | 				_exit(126);
 156 | 			}
 157 | 			fd_close(barrier[0]);
 158 | 			if(previous >= 0 && fd_dup2(previous, 0)) {
 159 | 				_exit(126);
 160 | 			}
 161 | 			if(background && !sh->jobs.interactive && previous < 0) {
 162 | 				int nullfd = open("/dev/null", O_RDONLY);
 163 | 				if(nullfd < 0) {
 164 | 					syserror("/dev/null");
 165 | 					_exit(126);
 166 | 				}
 167 | 				if(fd_dup2(nullfd, 0)) {
 168 | 					_exit(126);
 169 | 				}
 170 | 				if(nullfd != 0) {
 171 | 					fd_close(nullfd);
 172 | 				}
 173 | 			}
 174 | 			if(next[1] >= 0 && fd_dup2(next[1], 1)) {
 175 | 				_exit(126);
 176 | 			}
 177 | 			fd_close(previous);
 178 | 			fd_close(next[0]);
 179 | 			fd_close(next[1]);
 180 | 
 181 | 			// это копия таблицы родителя, процессы отсюда не завершаем
 182 | 			jobs_destroy(&sh->jobs, 0);
 183 | 			sh->jobs = (Jobs){0};
 184 | 			sh->group = group;
 185 | 			const Node *part = parts[i];
 186 | 			free(parts);
 187 | 			if(redirect_apply(part->redir, sh->status)) {
 188 | 				child_finish(sh, 1);
 189 | 			}
 190 | 			if(part->kind == SIMPLE) {
 191 | 				char **a = arguments(part, sh->status);
 192 | 				if(builtin_known(a[0])) {
 193 | 					int result = builtin_run(sh, a, part->argc);
 194 | 					arguments_free(a);
 195 | 					child_finish(sh, result);
 196 | 				}
 197 | 				external(a);
 198 | 			}
 199 | 			const Node *body = part;
 200 | 			if(part->kind == SUB) {
 201 | 				body = part->left;
 202 | 			}
 203 | 			int status = execute(sh, body);
 204 | 			if(sh->exiting) {
 205 | 				status = sh->exit_code;
 206 | 			}
 207 | 			child_finish(sh, status);
 208 | 		}
 209 | 		jobs_process(job, pid);
 210 | 		if(group_set(pid, sh->group ? sh->group : job->pgid)) {
 211 | 			failed = 1;
 212 | 		}
 213 | 		fd_close(previous);
 214 | 		fd_close(next[1]);
 215 | 		previous = next[0];
 216 | 	}
 217 | 	fd_close(previous);
 218 | 	fd_close(barrier[0]);
 219 | 	free(parts);
 220 | 	if(!background && !failed && jobs_terminal(&sh->jobs, job->pgid)) {
 221 | 		failed = 1;
 222 | 	}
 223 | 	if(failed) {
 224 | 		for(size_t i = 0; i < job->count; i++) {
 225 | 			if(kill(job->procs[i].pid, SIGKILL) < 0 && errno != ESRCH) {
 226 | 				syserror("kill");
 227 | 			}
 228 | 		}
 229 | 	}
 230 | 	// закрыли канал — дети могут продолжать работу
 231 | 	fd_close(barrier[1]);
 232 | 	if(failed) {
 233 | 		if(job->count) {
 234 | 			(void)jobs_wait(&sh->jobs, job, !background);
 235 | 		} else {
 236 | 			jobs_remove(&sh->jobs, job);
 237 | 		}
 238 | 		return 1;
 239 | 	}
 240 | 	if(background) {
 241 | 		fprintf(stderr, "[%d] %ld\n", job->id, (long)job->pgid);
 242 | 		return 0;
 243 | 	}
 244 | 	return jobs_wait(&sh->jobs, job, 1);
 245 | }
```

### exec.c: execute — строка 246

1. NULL/exiting возвращает прежний статус. SEQUENCE исполняет слева направо; после exit правая часть не вызывается.
2. BOTH/EITHER исполняют правую часть только при нужном результате левой. BACKGROUND вызывает launch без ожидания.
3. SIMPLE раскрывает аргументы. Builtin выполняется в текущем процессе, чтобы cd и exit меняли оболочку.
4. Перед перенаправленным builtin сохраняет fd; внутренний tty при конфликте временно переключает на резервную копию. Применяет redir, выполняет builtin, восстанавливает fd даже при ошибке.
5. Проверяет сброс stdout, освобождает аргументы. Внешняя SIMPLE и другие исполняемые виды идут в launch. Результат сохраняется в sh->status для следующего $?.

Исходник: [src/exec.c](src/exec.c). Номера слева — номера строк файла, не часть C.
```text
 246 | int execute(Shell *sh, const Node *n) {
 247 | 	if(!n || sh->exiting) {
 248 | 		return sh->status;
 249 | 	}
 250 | 	int s = 0;
 251 | 	switch(n->kind) {
 252 | 	case SEQUENCE:
 253 | 		execute(sh, n->left);
 254 | 		if(!sh->exiting) {
 255 | 			execute(sh, n->right);
 256 | 		}
 257 | 		return sh->status;
 258 | 	case BOTH:
 259 | 	case EITHER:
 260 | 		s = execute(sh, n->left);
 261 | 		if(!sh->exiting && ((n->kind == BOTH && s == 0) || (n->kind == EITHER && s != 0))) {
 262 | 			s = execute(sh, n->right);
 263 | 		}
 264 | 		break;
 265 | 	case BACKGROUND:
 266 | 		s = launch(sh, n->left, 1);
 267 | 		break;
 268 | 	case SIMPLE: {
 269 | 		char **a = arguments(n, sh->status);
 270 | 		if(builtin_known(a[0])) {
 271 | 			SavedFd *saved = NULL;
 272 | 			if(!n->redir) {
 273 | 				s = builtin_run(sh, a, n->argc);
 274 | 			} else if(redirect_save(n->redir, &saved)) {
 275 | 				s = 1;
 276 | 			} else {
 277 | 				int tty = sh->jobs.tty;
 278 | 				for(SavedFd *p = saved; p; p = p->next) {
 279 | 					if(p->target == tty && p->saved >= 0) {
 280 | 						sh->jobs.tty = p->saved;
 281 | 					}
 282 | 				}
 283 | 				if(redirect_apply(n->redir, sh->status) != 0) {
 284 | 					s = 1;
 285 | 				} else {
 286 | 					s = builtin_run(sh, a, n->argc);
 287 | 				}
 288 | 				sh->jobs.tty = tty;
 289 | 				if(redirect_restore(saved)) {
 290 | 					s = 1;
 291 | 				}
 292 | 			}
 293 | 			if(fflush(stdout) == EOF) {
 294 | 				syserror(a[0]);
 295 | 				clearerr(stdout);
 296 | 				s = 1;
 297 | 			}
 298 | 			arguments_free(a);
 299 | 			break;
 300 | 		}
 301 | 		arguments_free(a);
 302 | 		s = launch(sh, n, 0);
 303 | 		break;
 304 | 	}
 305 | 	default:
 306 | 		s = launch(sh, n, 0);
 307 | 		break;
 308 | 	}
 309 | 	sh->status = s;
 310 | 	return s;
 311 | }
```

### redir.c: fd_close — строка 11

Отрицательный fd пропускает как неоткрытый. Остальные закрывает через close с диагностикой ошибки. Значение переменной у вызывающего не меняет.

Исходник: [src/redir.c](src/redir.c). Номера слева — номера строк файла, не часть C.
```text
  11 | int fd_close(int fd) {
  12 | 	if(fd < 0) {
  13 | 		return 0;
  14 | 	}
  15 | 	if(close(fd) < 0) {
  16 | 		return syserror("close");
  17 | 	}
  18 | 	return 0;
  19 | }
```

### redir.c: fd_dup2 — строка 20

Повторяет dup2 при EINTR. После успеха to ссылается на тот же открытый объект, что from; from автоматически не закрывается.

Исходник: [src/redir.c](src/redir.c). Номера слева — номера строк файла, не часть C.
```text
  20 | int fd_dup2(int from, int to) {
  21 | 	int r;
  22 | 	do {
  23 | 		r = dup2(from, to);
  24 | 	} while(r < 0 && errno == EINTR);
  25 | 	return r < 0 ? syserror("dup2") : 0;
  26 | }
```

### redir.c: here_file — строка 29

mkstemp создаёт временный файл, unlink сразу убирает имя, но fd остаётся действующим. Цикл записывает весь текст с обработкой частичных записей/EINTR. Для here-string дописывает newline. lseek возвращает позицию к началу. Большое тело не заблокируется из-за ёмкости pipe до запуска читателя.

Исходник: [src/redir.c](src/redir.c). Номера слева — номера строк файла, не часть C.
```text
  29 | static int here_file(const char *text, int newline) {
  30 | 	char path[] = "/tmp/mysh-here-XXXXXX";
  31 | 	int fd = mkstemp(path);
  32 | 	if(fd < 0) {
  33 | 		syserror("here-document");
  34 | 		return -1;
  35 | 	}
  36 | 	if(unlink(path) < 0) {
  37 | 		syserror("unlink");
  38 | 		close(fd);
  39 | 		return -1;
  40 | 	}
  41 | 	size_t left = strlen(text);
  42 | 	while(left) {
  43 | 		ssize_t n = write(fd, text, left);
  44 | 		if(n < 0 && errno == EINTR) {
  45 | 			continue;
  46 | 		}
  47 | 		if(n <= 0) {
  48 | 			syserror("here-document write");
  49 | 			close(fd);
  50 | 			return -1;
  51 | 		}
  52 | 		text += n;
  53 | 		left -= (size_t)n;
  54 | 	}
  55 | 	if(newline) {
  56 | 		ssize_t n;
  57 | 		do {
  58 | 			n = write(fd, "\n", 1);
  59 | 		} while(n < 0 && errno == EINTR);
  60 | 		if(n != 1) {
  61 | 			syserror("here-string write");
  62 | 			close(fd);
  63 | 			return -1;
  64 | 		}
  65 | 	}
  66 | 	if(lseek(fd, 0, SEEK_SET) < 0) {
  67 | 		syserror("lseek");
  68 | 		close(fd);
  69 | 		return -1;
  70 | 	}
  71 | 	return fd;
  72 | }
```

### redir.c: redirect_apply — строка 73

1. Обходит список слева направо. <&/>& с '-' закрывает fd, с числом делает dup2; число уже проверено парсером.
2. Для << выбирает буквальную копию тела либо expand_body; прочие операнды проходят expand_status.
3. Here-doc/string получают временный fd; файлы открываются с O_RDONLY, O_APPEND или O_TRUNC. Права 0666 ограничиваются umask.
4. dup2 подключает к цели, временный номер закрывается, если отличается. Ошибка прекращает команду, но уже созданные/обнулённые файлы не откатывает.

Исходник: [src/redir.c](src/redir.c). Номера слева — номера строк файла, не часть C.
```text
  73 | int redirect_apply(const Redirect *r, int status) {
  74 | 	for(; r; r = r->next) {
  75 | 		if(r->kind == DUP_IN || r->kind == DUP_OUT) {
  76 | 			if(!strcmp(r->path, "-")) {
  77 | 				if(close(r->fd) < 0 && errno != EBADF) {
  78 | 					return syserror("close");
  79 | 				}
  80 | 			} else if(fd_dup2(atoi(r->path), r->fd)) {
  81 | 				return 1;
  82 | 			}
  83 | 			continue;
  84 | 		}
  85 | 		char *word;
  86 | 		if(r->kind == HEREDOC) {
  87 | 			if(r->expand_body) {
  88 | 				word = expand_body(r->body, status);
  89 | 			} else {
  90 | 				word = copy(r->body);
  91 | 			}
  92 | 		} else {
  93 | 			word = expand_status(r->path, r->status, status);
  94 | 		}
  95 | 		int fd;
  96 | 		if(r->kind == HEREDOC || r->kind == HERESTRING) {
  97 | 			fd = here_file(word, r->kind == HERESTRING);
  98 | 		} else {
  99 | 			int flags;
 100 | 			if(r->kind == IN) {
 101 | 				flags = O_RDONLY;
 102 | 			} else if(r->kind == APP) {
 103 | 				flags = O_WRONLY | O_CREAT | O_APPEND;
 104 | 			} else {
 105 | 				flags = O_WRONLY | O_CREAT | O_TRUNC;
 106 | 			}
 107 | 			do {
 108 | 				fd = open(word, flags, 0666);
 109 | 			} while(fd < 0 && errno == EINTR);
 110 | 			if(fd < 0) {
 111 | 				syserror(word);
 112 | 			}
 113 | 		}
 114 | 		free(word);
 115 | 		if(fd < 0) {
 116 | 			return 1;
 117 | 		}
 118 | 		if(fd_dup2(fd, r->fd)) {
 119 | 			fd_close(fd);
 120 | 			return 1;
 121 | 		}
 122 | 		if(fd != r->fd && fd_close(fd)) {
 123 | 			return 1;
 124 | 		}
 125 | 	}
 126 | 	return 0;
 127 | }
```

### redir.c: redirect_save — строка 128

Находит максимальный упомянутый номер среди целей и источников: резервные копии должны быть выше него. Сбрасывает stdio. Каждый target сохраняет один раз через F_DUPFD_CLOEXEC, включая исходные флаги. EBADF значит «раньше был закрыт», это допустимое состояние. При другой ошибке восстанавливает уже сохранённые fd.

Исходник: [src/redir.c](src/redir.c). Номера слева — номера строк файла, не часть C.
```text
 128 | int redirect_save(const Redirect *r, SavedFd **saved) {
 129 | 	*saved = NULL;
 130 | 
 131 | 	// копии fd не должны совпасть с номерами из команды
 132 | 	int high = 10;
 133 | 	for(const Redirect *p = r; p; p = p->next) {
 134 | 		if(p->fd >= high) {
 135 | 			high = p->fd;
 136 | 		}
 137 | 		if((p->kind == DUP_IN || p->kind == DUP_OUT) && strcmp(p->path, "-")) {
 138 | 			int source = atoi(p->path);
 139 | 			if(source > high) {
 140 | 				high = source;
 141 | 			}
 142 | 		}
 143 | 	}
 144 | 	if(high == INT_MAX) {
 145 | 		errno = EMFILE;
 146 | 		return syserror("descriptor backup");
 147 | 	}
 148 | 	if(fflush(NULL) == EOF) {
 149 | 		return syserror("flush");
 150 | 	}
 151 | 	for(; r; r = r->next) {
 152 | 		SavedFd *p = *saved;
 153 | 		while(p && p->target != r->fd) {
 154 | 			p = p->next;
 155 | 		}
 156 | 		if(p) {
 157 | 			continue;
 158 | 		}
 159 | 		int fd;
 160 | 		do {
 161 | 			fd = fcntl(r->fd, F_DUPFD_CLOEXEC, high + 1);
 162 | 		} while(fd < 0 && errno == EINTR);
 163 | 		if(fd < 0 && errno != EBADF) {
 164 | 			syserror("descriptor backup");
 165 | 			redirect_restore(*saved);
 166 | 			*saved = NULL;
 167 | 			return 1;
 168 | 		}
 169 | 		p = mem(sizeof(*p));
 170 | 		p->target = r->fd;
 171 | 		p->saved = fd;
 172 | 		p->flags = fd < 0 ? 0 : fcntl(r->fd, F_GETFD);
 173 | 		p->next = *saved;
 174 | 		*saved = p;
 175 | 	}
 176 | 	return 0;
 177 | }
```

### redir.c: redirect_restore — строка 178

Сбрасывает stdio, очищает индикаторы ошибок stdout/stderr. Изначально закрытый target закрывает; открытый восстанавливает через dup2 и возвращает флаги. Закрывает копии, освобождает записи, возвращает общий результат ошибок.

Исходник: [src/redir.c](src/redir.c). Номера слева — номера строк файла, не часть C.
```text
 178 | int redirect_restore(SavedFd *saved) {
 179 | 	int result = 0;
 180 | 	if(fflush(NULL) == EOF) {
 181 | 		result = 1;
 182 | 	}
 183 | 	clearerr(stdout);
 184 | 	clearerr(stderr);
 185 | 	while(saved) {
 186 | 		SavedFd *next = saved->next;
 187 | 		if(saved->saved < 0) {
 188 | 			if(close(saved->target) < 0 && errno != EBADF) {
 189 | 				result = syserror("close");
 190 | 			}
 191 | 		} else {
 192 | 			if(fd_dup2(saved->saved, saved->target)) {
 193 | 				result = 1;
 194 | 			} else if(fcntl(saved->target, F_SETFD, saved->flags) < 0) {
 195 | 				result = syserror("restore descriptor flags");
 196 | 			}
 197 | 			if(fd_close(saved->saved)) {
 198 | 				result = 1;
 199 | 			}
 200 | 		}
 201 | 		free(saved);
 202 | 		saved = next;
 203 | 	}
 204 | 	return result;
 205 | }
```

### jobs.c: jobs_terminal — строка 12

Без интерактивности ничего не делает. Иначе tcsetpgrp назначает foreground-группу терминала, повторяясь при EINTR. Клавиатурные сигналы теперь получает эта группа.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
  12 | int jobs_terminal(Jobs *j, pid_t pgid) {
  13 | 	if(!j->interactive) {
  14 | 		return 0;
  15 | 	}
  16 | 	int r;
  17 | 	do {
  18 | 		r = tcsetpgrp(j->tty, pgid);
  19 | 	} while(r < 0 && errno == EINTR);
  20 | 	return r < 0 ? syserror("tcsetpgrp") : 0;
  21 | }
```

### jobs.c: jobs_init — строка 22

Обнуляет таблицу, сохраняет интерактивность/PID, tty=-1. Настраивает сигналы. Для терминала дублирует stdin в CLOEXEC fd, создаёт группу оболочки, назначает её foreground и сохраняет обычные termios.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
  22 | int jobs_init(Jobs *j, int interactive) {
  23 | 	*j = (Jobs){.interactive = interactive, .tty = -1, .shell_pgid = getpid()};
  24 | 	if(signals_setup(interactive)) {
  25 | 		return 1;
  26 | 	}
  27 | 	if(!interactive) {
  28 | 		return 0;
  29 | 	}
  30 | 	do {
  31 | 		j->tty = fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3);
  32 | 	} while(j->tty < 0 && errno == EINTR);
  33 | 	if(j->tty < 0) {
  34 | 		return syserror("terminal dup");
  35 | 	}
  36 | 	if(setpgid(0, 0) < 0 && !(errno == EPERM && getpgrp() == getpid())) {
  37 | 		return syserror("setpgid");
  38 | 	}
  39 | 	if(jobs_terminal(j, j->shell_pgid)) {
  40 | 		return 1;
  41 | 	}
  42 | 	if(tcgetattr(j->tty, &j->modes) < 0) {
  43 | 		return syserror("tcgetattr");
  44 | 	}
  45 | 	return 0;
  46 | }
```

### jobs.c: jobs_add — строка 47

Ищет первый свободный положительный номер. Выделяет Job, копирует подпись, фон, увеличивает счётчик активности и вставляет в начало списка. Процессов пока нет.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
  47 | Job *jobs_add(Jobs *j, const char *label, int background) {
  48 | 	int id = 1;
  49 | 	for(;; id++) {
  50 | 		Job *p = j->head;
  51 | 		while(p && p->id != id) {
  52 | 			p = p->next;
  53 | 		}
  54 | 		if(!p) {
  55 | 			break;
  56 | 		}
  57 | 	}
  58 | 	Job *p = mem(sizeof(*p));
  59 | 	p->id = id;
  60 | 	p->label = copy(label);
  61 | 	p->background = background;
  62 | 	p->order = ++j->clock;
  63 | 	p->next = j->head;
  64 | 	j->head = p;
  65 | 	return p;
  66 | }
```

### jobs.c: jobs_process — строка 67

Расширяет массив Process и добавляет PID с нулевыми флагами. Первый PID становится PGID задания.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
  67 | void jobs_process(Job *j, pid_t pid) {
  68 | 	j->procs = resize(j->procs, (j->count + 1) * sizeof(Process));
  69 | 	j->procs[j->count++] = (Process){.pid = pid};
  70 | 	if(!j->pgid) {
  71 | 		j->pgid = pid;
  72 | 	}
  73 | }
```

### jobs.c: job_state — строка 75

Считает живые/работающие процессы. Нет живых — 2 Done; живые есть, работающих нет — 1 Stopped; иначе 0 Running. Остановка только sleep 222 не останавливает всё работающее задание.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
  75 | int job_state(const Job *j) {
  76 | 	int live = 0, running = 0;
  77 | 	for(size_t i = 0; i < j->count; i++) {
  78 | 		if(!j->procs[i].done) {
  79 | 			live++;
  80 | 			if(!j->procs[i].stopped) {
  81 | 				running++;
  82 | 			}
  83 | 		}
  84 | 	}
  85 | 	if(live == 0) {
  86 | 		return 2;
  87 | 	}
  88 | 	if(running == 0) {
  89 | 		return 1;
  90 | 	}
  91 | 	return 0;
  92 | }
```

### jobs.c: job_status — строка 93

Для остановленного задания ищет живую остановленную стадию, даже если последняя уже закончилась. Иначе берёт wait-status последней стадии и декодирует WIF...: exit-код либо 128+сигнал. Сам wait-status не равен коду команды.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
  93 | int job_status(const Job *j) {
  94 | 	if(!j->count) {
  95 | 		return 1;
  96 | 	}
  97 | 
  98 | 	// последний процесс мог уже закончиться, ищем остановленный
  99 | 	if(job_state(j) == 1) {
 100 | 		for(size_t i = j->count; i > 0; i--) {
 101 | 			if(!j->procs[i - 1].done && j->procs[i - 1].stopped) {
 102 | 				return 128 + WSTOPSIG(j->procs[i - 1].status);
 103 | 			}
 104 | 		}
 105 | 	}
 106 | 	int s = j->procs[j->count - 1].status;
 107 | 	if(WIFEXITED(s)) {
 108 | 		return WEXITSTATUS(s);
 109 | 	}
 110 | 	if(WIFSIGNALED(s)) {
 111 | 		return 128 + WTERMSIG(s);
 112 | 	}
 113 | 	if(WIFSTOPPED(s)) {
 114 | 		return 128 + WSTOPSIG(s);
 115 | 	}
 116 | 	return 0;
 117 | }
```

### jobs.c: update — строка 118

Находит Process по PID, сохраняет status, вычисляет done/stopped. При смене общего состояния разрешает уведомление, при полной остановке обновляет порядок активности для '+'.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
 118 | static void update(Jobs *j, pid_t pid, int status) {
 119 | 	for(Job *p = j->head; p; p = p->next) {
 120 | 		for(size_t i = 0; i < p->count; i++) {
 121 | 			if(p->procs[i].pid == pid) {
 122 | 				int before = job_state(p);
 123 | 				Process *q = &p->procs[i];
 124 | 				q->status = status;
 125 | 				q->done = WIFEXITED(status) || WIFSIGNALED(status);
 126 | 				q->stopped = WIFSTOPPED(status);
 127 | 				if(before != job_state(p)) {
 128 | 					p->notified = 0;
 129 | 					if(job_state(p) == 1) {
 130 | 						p->order = ++j->clock;
 131 | 					}
 132 | 				}
 133 | 				return;
 134 | 			}
 135 | 		}
 136 | 	}
 137 | }
```

### jobs.c: jobs_poll — строка 139

Цикл waitpid(-1,...,WNOHANG|WUNTRACED|WCONTINUED) забирает события любых детей без ожидания, включая остановку/продолжение. Каждое передаёт update. EINTR повторяет, ECHILD допустим.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
 139 | void jobs_poll(Jobs *j) {
 140 | 	int s;
 141 | 	pid_t p;
 142 | 	for(;;) {
 143 | 		p = waitpid(-1, &s, WNOHANG | WUNTRACED | WCONTINUED);
 144 | 		if(p > 0) {
 145 | 			update(j, p, s);
 146 | 		} else if(p < 0 && errno == EINTR) {
 147 | 			continue;
 148 | 		} else {
 149 | 			if(p < 0 && errno != ECHILD) {
 150 | 				syserror("waitpid");
 151 | 			}
 152 | 			break;
 153 | 		}
 154 | 	}
 155 | }
```

### jobs.c: jobs_remove — строка 156

Указателем на указатель находит ссылку на Job, переключает её на next, освобождает label/procs/Job. Самих процессов не завершает.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
 156 | void jobs_remove(Jobs *j, Job *p) {
 157 | 	Job **q = &j->head;
 158 | 	while(*q && *q != p) {
 159 | 		q = &(*q)->next;
 160 | 	}
 161 | 	if(*q) {
 162 | 		*q = p->next;
 163 | 	}
 164 | 	free(p->label);
 165 | 	free(p->procs);
 166 | 	free(p);
 167 | }
```

### jobs.c: current — строка 168

Ищет незавершённое задание с максимальным order, кроме except. Так выбираются текущая и предыдущая записи независимо от PID.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
 168 | static Job *current(Jobs *j, Job *except) {
 169 | 	Job *best = NULL;
 170 | 	for(Job *p = j->head; p; p = p->next) {
 171 | 		if(p != except && job_state(p) != 2 && (!best || p->order > best->order)) {
 172 | 			best = p;
 173 | 		}
 174 | 	}
 175 | 	return best;
 176 | }
```

### jobs.c: jobs_find — строка 177

NULL/%+ выбирают текущее, %- — предыдущее. `%число` ищет номер задания, просто число — PID среди всех стадий. При ошибке возвращает NULL.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
 177 | Job *jobs_find(Jobs *j, const char *s) {
 178 | 	if(!s || !strcmp(s, "%+")) {
 179 | 		return current(j, NULL);
 180 | 	}
 181 | 	if(!strcmp(s, "%-")) {
 182 | 		return current(j, current(j, NULL));
 183 | 	}
 184 | 	char *end;
 185 | 	errno = 0;
 186 | 	long n = strtol(s + (*s == '%'), &end, 10);
 187 | 	if(errno || *end || n <= 0) {
 188 | 		return NULL;
 189 | 	}
 190 | 	for(Job *p = j->head; p; p = p->next) {
 191 | 		if(*s == '%' && p->id == n) {
 192 | 			return p;
 193 | 		}
 194 | 		if(*s != '%') {
 195 | 			for(size_t i = 0; i < p->count; i++) {
 196 | 				if(p->procs[i].pid == n) {
 197 | 					return p;
 198 | 				}
 199 | 			}
 200 | 		}
 201 | 	}
 202 | 	return NULL;
 203 | }
```

### jobs.c: jobs_print — строка 204

Собирает события, определяет '+'/'-', печатает состояния. Режим notify пропускает Running и уже сообщённые. После печати отдельным проходом удаляет Done. Однократное уведомление Done после kill допустимо.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
 204 | void jobs_print(Jobs *j, int notify) {
 205 | 	jobs_poll(j);
 206 | 	Job *cur = current(j, NULL), *prev = current(j, cur);
 207 | 	for(Job *p = j->head; p; p = p->next) {
 208 | 		int state = job_state(p);
 209 | 		if(notify && (!state || p->notified)) {
 210 | 			continue;
 211 | 		}
 212 | 		char mark = ' ';
 213 | 		if(p == cur) {
 214 | 			mark = '+';
 215 | 		} else if(p == prev) {
 216 | 			mark = '-';
 217 | 		}
 218 | 		const char *name = "Running";
 219 | 		if(state == 2) {
 220 | 			name = "Done";
 221 | 		} else if(state == 1) {
 222 | 			name = "Stopped";
 223 | 		}
 224 | 		printf("[%d]%c  %-23s %s\n", p->id, mark, name, p->label);
 225 | 		p->notified = 1;
 226 | 	}
 227 | 
 228 | 	Job *p = j->head;
 229 | 	while(p) {
 230 | 		Job *next = p->next;
 231 | 		if(job_state(p) == 2 && p->notified) {
 232 | 			jobs_remove(j, p);
 233 | 		}
 234 | 		p = next;
 235 | 	}
 236 | }
```

### jobs.c: jobs_resume — строка 237

Снимает stopped, обновляет активность и notified. SIGCONT отправляет вызывающая builtin, не эта функция.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
 237 | void jobs_resume(Jobs *j, Job *p) {
 238 | 	for(size_t i = 0; i < p->count; i++) {
 239 | 		p->procs[i].stopped = 0;
 240 | 	}
 241 | 	p->order = ++j->clock;
 242 | 	p->notified = 0;
 243 | }
```

### jobs.c: jobs_wait — строка 244

1. Для foreground передаёт терминал. Пока общее состояние Running, ждёт событие любого ребёнка и обновляет его запись.
2. Выходит только после завершения всех или остановки всех оставшихся. Поэтому sleep 3 | sleep 1 ждёт около трёх секунд.
3. Сохраняет termios остановленного задания, возвращает терминал оболочке и восстанавливает её режимы.
4. Вычисляет код до удаления Job. Done удаляет, Stopped оставляет для bg/fg.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
 244 | int jobs_wait(Jobs *j, Job *p, int foreground) {
 245 | 	int failed = 0;
 246 | 	if(foreground && jobs_terminal(j, p->pgid)) {
 247 | 		return 1;
 248 | 	}
 249 | 	while(job_state(p) == 0) {
 250 | 		int s;
 251 | 		pid_t pid = waitpid(-1, &s, WUNTRACED | WCONTINUED);
 252 | 		if(pid > 0) {
 253 | 			update(j, pid, s);
 254 | 		} else if(errno == EINTR) {
 255 | 			continue;
 256 | 		} else {
 257 | 			if(errno != ECHILD) {
 258 | 				syserror("waitpid");
 259 | 			}
 260 | 			failed = 1;
 261 | 			break;
 262 | 		}
 263 | 	}
 264 | 	if(foreground && j->interactive) {
 265 | 		if(job_state(p) == 1) {
 266 | 			if(tcgetattr(j->tty, &p->modes) < 0) {
 267 | 				syserror("tcgetattr");
 268 | 			} else {
 269 | 				p->has_modes = 1;
 270 | 			}
 271 | 		}
 272 | 		if(jobs_terminal(j, j->shell_pgid)) {
 273 | 			failed = 1;
 274 | 		}
 275 | 		int r;
 276 | 		do {
 277 | 			r = tcsetattr(j->tty, TCSADRAIN, &j->modes);
 278 | 		} while(r < 0 && errno == EINTR);
 279 | 		if(r < 0) {
 280 | 			syserror("tcsetattr");
 281 | 			failed = 1;
 282 | 		}
 283 | 	}
 284 | 	int status = failed ? 1 : job_status(p);
 285 | 	if(job_state(p) == 2) {
 286 | 		jobs_remove(j, p);
 287 | 	} else {
 288 | 		p->background = 1;
 289 | 	}
 290 | 	return status;
 291 | }
```

### jobs.c: jobs_stopped — строка 292

Собирает события и ищет полностью остановленное задание. Используется для предупреждения при exit.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
 292 | int jobs_stopped(Jobs *j) {
 293 | 	jobs_poll(j);
 294 | 	for(Job *p = j->head; p; p = p->next) {
 295 | 		if(job_state(p) == 1) {
 296 | 			return 1;
 297 | 		}
 298 | 	}
 299 | 	return 0;
 300 | }
```

### jobs.c: jobs_destroy — строка 301

При terminate=1 посылает SIGKILL живым группам/известным PID и собирает детей waitpid. Всегда удаляет записи и закрывает внутренний tty. terminate=0 нужен копии после fork, чтобы не убивать задания родителя.

Исходник: [src/jobs.c](src/jobs.c). Номера слева — номера строк файла, не часть C.
```text
 301 | void jobs_destroy(Jobs *j, int terminate) {
 302 | 	if(terminate) {
 303 | 		for(Job *p = j->head; p; p = p->next) {
 304 | 			if(job_state(p) != 2) {
 305 | 
 306 | 				if(kill(-p->pgid, SIGKILL) < 0 && errno != ESRCH) {
 307 | 					syserror("kill");
 308 | 				}
 309 | 				for(size_t i = 0; i < p->count; i++) {
 310 | 					if(!p->procs[i].done && kill(p->procs[i].pid, SIGKILL) < 0 && errno != ESRCH) {
 311 | 						syserror("kill");
 312 | 					}
 313 | 				}
 314 | 			}
 315 | 		}
 316 | 	}
 317 | 	while(j->head) {
 318 | 		Job *p = j->head;
 319 | 		if(terminate) {
 320 | 			for(size_t i = 0; i < p->count; i++) {
 321 | 				if(!p->procs[i].done) {
 322 | 					int s;
 323 | 					pid_t r;
 324 | 					do {
 325 | 						r = waitpid(p->procs[i].pid, &s, 0);
 326 | 					} while(r < 0 && errno == EINTR);
 327 | 					if(r < 0 && errno != ECHILD) {
 328 | 						syserror("waitpid");
 329 | 					}
 330 | 				}
 331 | 			}
 332 | 		}
 333 | 		jobs_remove(j, p);
 334 | 	}
 335 | 	if(j->interactive && j->tty >= 0) {
 336 | 		if(close(j->tty) < 0) {
 337 | 			syserror("terminal close");
 338 | 		}
 339 | 		j->tty = -1;
 340 | 	}
 341 | }
```

### signals.c: child_event — строка 8

Сохраняет errno, ставит changed=1, восстанавливает errno. Не печатает и не меняет таблицу из обработчика: сигнал мог прервать работу с памятью.

Исходник: [src/signals.c](src/signals.c). Номера слева — номера строк файла, не часть C.
```text
   8 | static void child_event(int sig) {
   9 | 	int saved = errno;
  10 | 	(void)sig;
  11 | 	changed = 1;
  12 | 	errno = saved;
  13 | }
```

### signals.c: prompt_event — строка 14

Сохраняет номер сигнала в interrupted, сохранив errno. Основной код обработает событие позже.

Исходник: [src/signals.c](src/signals.c). Номера слева — номера строк файла, не часть C.
```text
  14 | static void prompt_event(int sig) {
  15 | 	int saved = errno;
  16 | 	interrupted = sig;
  17 | 	errno = saved;
  18 | }
```

### signals.c: install — строка 19

Заполняет sigaction обработчиком/флагами, очищает маску и устанавливает действие. Ошибки возвращает вызывающему.

Исходник: [src/signals.c](src/signals.c). Номера слева — номера строк файла, не часть C.
```text
  19 | static int install(int sig, void (*handler)(int), int flags) {
  20 | 	struct sigaction a = {0};
  21 | 	a.sa_handler = handler;
  22 | 	a.sa_flags = flags;
  23 | 	if(sigemptyset(&a.sa_mask) < 0 || sigaction(sig, &a, 0) < 0) {
  24 | 		return syserror("sigaction");
  25 | 	}
  26 | 	return 0;
  27 | }
```

### signals.c: signals_setup — строка 28

Устанавливает SIGCHLD с SA_RESTART для возобновляемых системных вызовов. Интерактивная оболочка игнорирует сигналы управления терминалом; у детей это сбрасывается.

Исходник: [src/signals.c](src/signals.c). Номера слева — номера строк файла, не часть C.
```text
  28 | int signals_setup(int interactive) {
  29 | 
  30 | 	// после SIGCHLD прерванная запись должна продолжиться
  31 | 	if(install(SIGCHLD, child_event, SA_RESTART)) {
  32 | 		return 1;
  33 | 	}
  34 | 	if(interactive) {
  35 | 		int sigs[] = {SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU};
  36 | 		for(unsigned i = 0; i < sizeof(sigs) / sizeof(*sigs); i++) {
  37 | 			if(install(sigs[i], SIG_IGN, 0)) {
  38 | 				return 1;
  39 | 			}
  40 | 		}
  41 | 	}
  42 | 	return 0;
  43 | }
```

### signals.c: signals_child — строка 44

Возвращает SIG_DFL для INT, QUIT, TSTP, TTIN, TTOU, CHLD, PIPE. Иначе ребёнок мог унаследовать игнорирование Ctrl+C.

Исходник: [src/signals.c](src/signals.c). Номера слева — номера строк файла, не часть C.
```text
  44 | int signals_child(void) {
  45 | 	int sigs[] = {SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU, SIGCHLD, SIGPIPE};
  46 | 	for(unsigned i = 0; i < sizeof(sigs) / sizeof(*sigs); i++) {
  47 | 		if(install(sigs[i], SIG_DFL, 0)) {
  48 | 			return 1;
  49 | 		}
  50 | 	}
  51 | 	return 0;
  52 | }
```

### signals.c: signals_prompt — строка 53

На время приглашения включает обработчики INT/TSTP, вне этого режима — игнорирование.

Исходник: [src/signals.c](src/signals.c). Номера слева — номера строк файла, не часть C.
```text
  53 | int signals_prompt(int enabled) {
  54 | 	if(install(SIGINT, enabled ? prompt_event : SIG_IGN, 0)) {
  55 | 		return 1;
  56 | 	}
  57 | 	return install(SIGTSTP, enabled ? prompt_event : SIG_IGN, 0);
  58 | }
```

### signals.c: signals_interrupt — строка 59

Забирает и очищает interrupted: один сигнал не должен отменять каждый следующий ввод.

Исходник: [src/signals.c](src/signals.c). Номера слева — номера строк файла, не часть C.
```text
  59 | int signals_interrupt(void) {
  60 | 	int sig = interrupted;
  61 | 	interrupted = 0;
  62 | 	return sig;
  63 | }
```

### signals.c: signals_child_changed — строка 64

Забирает и очищает changed. Это подсказка собрать события, а не число завершённых детей; jobs_poll всё равно забирает все доступные.

Исходник: [src/signals.c](src/signals.c). Номера слева — номера строк файла, не часть C.
```text
  64 | int signals_child_changed(void) {
  65 | 	int flag = changed;
  66 | 	changed = 0;
  67 | 	return flag;
  68 | }
```

### builtins.c: builtin_known — строка 11

Сравнивает имя с массивом встроенных до NULL. 1 означает совпадение, 0 — внешнюю команду.

Исходник: [src/builtins.c](src/builtins.c). Номера слева — номера строк файла, не часть C.
```text
  11 | int builtin_known(const char *s) {
  12 | 	const char *names[] = {"cd", "pwd", "echo", "help", "exit", "jobs",
  13 | 						   "fg", "bg",	"kill", "wait", NULL};
  14 | 	for(int i = 0; names[i]; i++) {
  15 | 		if(!strcmp(s, names[i])) {
  16 | 			return 1;
  17 | 		}
  18 | 	}
  19 | 	return 0;
  20 | }
```

### builtins.c: usage — строка 21

Печатает сообщение о неверных аргументах, возвращает 2.

Исходник: [src/builtins.c](src/builtins.c). Номера слева — номера строк файла, не часть C.
```text
  21 | static int usage(const char *s) {
  22 | 	error(s, "invalid arguments");
  23 | 	return 2;
  24 | }
```

### builtins.c: number — строка 25

Обнуляет errno, вызывает strtol, проверяет наличие цифр, отсутствие хвоста и переполнения. Число записывается через long *n.

Исходник: [src/builtins.c](src/builtins.c). Номера слева — номера строк файла, не часть C.
```text
  25 | static int number(const char *s, long *n) {
  26 | 	char *e;
  27 | 	errno = 0;
  28 | 	*n = strtol(s, &e, 10);
  29 | 	return !errno && e != s && !*e;
  30 | }
```

### builtins.c: signal_number — строка 31

Принимает число в заданном диапазоне либо имя из таблицы с необязательным SIG. Неизвестное даёт -1. Окончательную допустимость номера проверяет системный kill.

Исходник: [src/builtins.c](src/builtins.c). Номера слева — номера строк файла, не часть C.
```text
  31 | static int signal_number(const char *s) {
  32 | 	long n;
  33 | 	if(number(s, &n)) {
  34 | 		return n >= 0 && n < 128 ? (int)n : -1;
  35 | 	}
  36 | 	if(!strncmp(s, "SIG", 3)) {
  37 | 		s += 3;
  38 | 	}
  39 | 	struct {
  40 | 		const char *name;
  41 | 		int value;
  42 | 	} names[] = {{"HUP", SIGHUP},		{"INT", SIGINT},   {"QUIT", SIGQUIT}, {"ILL", SIGILL},
  43 | 				 {"ABRT", SIGABRT},		{"FPE", SIGFPE},   {"KILL", SIGKILL}, {"SEGV", SIGSEGV},
  44 | 				 {"PIPE", SIGPIPE},		{"ALRM", SIGALRM}, {"TERM", SIGTERM}, {"USR1", SIGUSR1},
  45 | 				 {"USR2", SIGUSR2},		{"CHLD", SIGCHLD}, {"CONT", SIGCONT}, {"STOP", SIGSTOP},
  46 | 				 {"TSTP", SIGTSTP},		{"TTIN", SIGTTIN}, {"TTOU", SIGTTOU}, {"BUS", SIGBUS},
  47 | 				 {"TRAP", SIGTRAP},		{"URG", SIGURG},   {"XCPU", SIGXCPU}, {"XFSZ", SIGXFSZ},
  48 | 				 {"VTALRM", SIGVTALRM}, {"PROF", SIGPROF}, {NULL, 0}};
  49 | 	for(int i = 0; names[i].name; i++) {
  50 | 		if(!strcmp(s, names[i].name)) {
  51 | 			return names[i].value;
  52 | 		}
  53 | 	}
  54 | 	return -1;
  55 | }
```

### builtins.c: settle_signals — строка 58

После остановки/завершения группы собирает статусы до достижения состояния, максимум 100 ожиданий по 2 мс. Уменьшает гонку `kill %1; jobs`, но не ждёт бесконечно программу, игнорирующую TERM.

Исходник: [src/builtins.c](src/builtins.c). Номера слева — номера строк файла, не часть C.
```text
  58 | static void settle_signals(Jobs *j, Job **targets, size_t count, int sig) {
  59 | 	int stopping = sig == SIGSTOP || sig == SIGTSTP || sig == SIGTTIN || sig == SIGTTOU;
  60 | 	int ending = sig == SIGTERM || sig == SIGHUP || sig == SIGKILL;
  61 | 	if(!stopping && !ending) {
  62 | 		return;
  63 | 	}
  64 | 	for(int attempt = 0; attempt < 100; attempt++) {
  65 | 		jobs_poll(j);
  66 | 		int pending = 0;
  67 | 		for(size_t i = 0; i < count; i++) {
  68 | 			int state = job_state(targets[i]);
  69 | 			if(ending ? state != 2 : state == 0) {
  70 | 				pending = 1;
  71 | 			}
  72 | 		}
  73 | 		if(!pending) {
  74 | 			return;
  75 | 		}
  76 | 		struct timespec delay = {0, 2000000};
  77 | 		while(nanosleep(&delay, &delay) < 0 && errno == EINTR) {
  78 | 		}
  79 | 	}
  80 | 	jobs_poll(j);
  81 | }
```

### builtins.c: builtin_run — строка 82

1. Ветви выбираются по a[0], c включает имя команды. Каждая проверяет аргументы.
2. cd берёт каталог либо HOME, вызывает chdir; cd - здесь нет. pwd увеличивает буфер getcwd при ERANGE, печатает/освобождает.
3. echo распознаёт первую -n, печатает аргументы с пробелами, без интерпретации escape. help печатает справку.
4. exit берёт прежний статус либо число, приводит modulo 256, выставляет exiting/exit_code. Первый выход со Stopped предупреждает, повторный разрешён.
5. jobs вызывает jobs_print. fg/bg выбирают Job в интерактивном режиме; fg передаёт терминал/режимы. SIGCONT отправляется всей группе, jobs_resume обновляет таблицу; fg ждёт, bg возвращается.
6. kill разбирает -s SIGNAL/-SIGNAL и каждую цель. %n превращает в отрицательный PGID; число — цель системного kill. Ошибка одной цели не отменяет остальные.
7. Для TERM/HUP по заданию добавляет CONT, чтобы остановленный процесс обработал ожидающий сигнал. Обновляет флаги, вызывает settle_signals.
8. wait с аргументом ждёт задание, неизвестное даёт 127. Без аргументов обходит записи, пропуская Stopped; next сохраняет заранее, потому что jobs_wait может удалить Job. Финальный 127 защищает от неизвестного builtin.

Исходник: [src/builtins.c](src/builtins.c). Номера слева — номера строк файла, не часть C.
```text
  82 | int builtin_run(Shell *sh, char **a, size_t c) {
  83 | 	const char *name = a[0];
  84 | 	Jobs *j = &sh->jobs;
  85 | 	if(!strcmp(name, "cd")) {
  86 | 		if(c > 2 || (c == 2 && !strcmp(a[1], "-"))) {
  87 | 			return usage(name);
  88 | 		}
  89 | 		const char *p = c == 2 ? a[1] : getenv("HOME");
  90 | 		if(!p) {
  91 | 			error(name, "HOME is not set");
  92 | 			return 1;
  93 | 		}
  94 | 		return chdir(p) < 0 ? syserror(name) : 0;
  95 | 	}
  96 | 	if(!strcmp(name, "pwd")) {
  97 | 		if(c != 1) {
  98 | 			return usage(name);
  99 | 		}
 100 | 		size_t size = 256;
 101 | 		char *p = NULL;
 102 | 		for(;;) {
 103 | 			p = resize(p, size);
 104 | 			if(getcwd(p, size)) {
 105 | 				break;
 106 | 			}
 107 | 			if(errno != ERANGE) {
 108 | 				free(p);
 109 | 				return syserror(name);
 110 | 			}
 111 | 			size *= 2;
 112 | 		}
 113 | 		int r = puts(p);
 114 | 		free(p);
 115 | 		return r == EOF ? syserror(name) : 0;
 116 | 	}
 117 | 	if(!strcmp(name, "echo")) {
 118 | 		int no = c > 1 && !strcmp(a[1], "-n");
 119 | 		size_t start = no ? 2 : 1;
 120 | 		for(size_t i = start; i < c; i++) {
 121 | 			if(i > start && putchar(' ') == EOF) {
 122 | 				return syserror(name);
 123 | 			}
 124 | 			if(fputs(a[i], stdout) == EOF) {
 125 | 				return syserror(name);
 126 | 			}
 127 | 		}
 128 | 		if(!no && putchar('\n') == EOF) {
 129 | 			return syserror(name);
 130 | 		}
 131 | 		return 0;
 132 | 	}
 133 | 	if(!strcmp(name, "help")) {
 134 | 		if(c != 1) {
 135 | 			return usage(name);
 136 | 		}
 137 | 		return puts("cd [dir] - change directory\npwd - current directory\necho [-n] [args] - "
 138 | 					"print arguments\nhelp - this help\nexit [code] - exit shell\njobs - list "
 139 | 					"jobs\nfg [%n] - foreground job\nbg [%n] - continue job\nkill [-s "
 140 | 					"SIGNAL|-SIGNAL] target ... - send signal\nwait [pid|%n] - wait for jobs") < 0
 141 | 				   ? syserror(name)
 142 | 				   : 0;
 143 | 	}
 144 | 	if(!strcmp(name, "exit")) {
 145 | 		if(c > 2) {
 146 | 			return usage(name);
 147 | 		}
 148 | 		long n = sh->status;
 149 | 		if(c == 2 && !number(a[1], &n)) {
 150 | 			error(name, "numeric argument required");
 151 | 			n = 2;
 152 | 		}
 153 | 		if(jobs_stopped(j) && !sh->exit_warned) {
 154 | 			sh->exit_warned = 1;
 155 | 			error(name, "there are stopped jobs; repeat exit to leave");
 156 | 			return 1;
 157 | 		}
 158 | 		sh->exiting = 1;
 159 | 		sh->exit_code = (int)((n % 256 + 256) % 256);
 160 | 		return sh->exit_code;
 161 | 	}
 162 | 	if(!strcmp(name, "jobs")) {
 163 | 		if(c != 1) {
 164 | 			return usage(name);
 165 | 		}
 166 | 		jobs_print(j, 0);
 167 | 		return 0;
 168 | 	}
 169 | 	if(!strcmp(name, "fg") || !strcmp(name, "bg")) {
 170 | 		if(c > 2 || (c == 2 && a[1][0] != '%')) {
 171 | 			return usage(name);
 172 | 		}
 173 | 		if(!j->interactive) {
 174 | 			error(name, "job control is disabled");
 175 | 			return 1;
 176 | 		}
 177 | 		jobs_poll(j);
 178 | 		Job *p = jobs_find(j, c == 2 ? a[1] : NULL);
 179 | 		if(!p || job_state(p) == 2) {
 180 | 			error(name, "no such job");
 181 | 			return 1;
 182 | 		}
 183 | 		int fg = !strcmp(name, "fg");
 184 | 		if(fg) {
 185 | 			if(puts(p->label) == EOF || fflush(stdout) == EOF) {
 186 | 				return syserror(name);
 187 | 			}
 188 | 			if(jobs_terminal(j, p->pgid)) {
 189 | 				return 1;
 190 | 			}
 191 | 			if(p->has_modes && tcsetattr(j->tty, TCSADRAIN, &p->modes) < 0) {
 192 | 				syserror("tcsetattr");
 193 | 				jobs_terminal(j, j->shell_pgid);
 194 | 				return 1;
 195 | 			}
 196 | 		}
 197 | 		if(kill(-p->pgid, SIGCONT) < 0) {
 198 | 			if(fg) {
 199 | 				jobs_terminal(j, j->shell_pgid);
 200 | 			}
 201 | 			return syserror(name);
 202 | 		}
 203 | 		jobs_resume(j, p);
 204 | 		p->background = !fg;
 205 | 		return fg ? jobs_wait(j, p, 1) : 0;
 206 | 	}
 207 | 	if(!strcmp(name, "kill")) {
 208 | 		int sig = SIGTERM;
 209 | 		size_t i = 1;
 210 | 		if(i < c && !strcmp(a[i], "-s")) {
 211 | 			if(i + 1 >= c) {
 212 | 				return usage(name);
 213 | 			}
 214 | 			sig = signal_number(a[i + 1]);
 215 | 			i += 2;
 216 | 		} else if(i < c && a[i][0] == '-') {
 217 | 			sig = signal_number(a[i++] + 1);
 218 | 		}
 219 | 		if(sig < 0 || i == c) {
 220 | 			return usage(name);
 221 | 		}
 222 | 		int result = 0;
 223 | 		Job **targets = mem((c - i) * sizeof(*targets));
 224 | 		size_t target_count = 0;
 225 | 		jobs_poll(j);
 226 | 		for(; i < c; i++) {
 227 | 			pid_t pid;
 228 | 			Job *target_job = NULL;
 229 | 			long n;
 230 | 			if(a[i][0] == '%') {
 231 | 				Job *p = jobs_find(j, a[i]);
 232 | 				if(!p) {
 233 | 					error(name, "no such job");
 234 | 					result = 1;
 235 | 					continue;
 236 | 				}
 237 | 				pid = -p->pgid;
 238 | 				target_job = p;
 239 | 			} else if(!number(a[i], &n) || n < INT_MIN || n > INT_MAX) {
 240 | 				result = usage(name);
 241 | 				continue;
 242 | 			} else {
 243 | 				pid = (pid_t)n;
 244 | 			}
 245 | 			if(kill(pid, sig) < 0) {
 246 | 				result = syserror(name);
 247 | 				continue;
 248 | 			}
 249 | 			if(target_job) {
 250 | 				targets[target_count++] = target_job;
 251 | 			}
 252 | 			if(target_job && (sig == SIGTERM || sig == SIGHUP)) {
 253 | 
 254 | 				// остановленному процессу нужен CONT, иначе TERM останется ждать
 255 | 				if(kill(pid, SIGCONT) < 0 && errno != ESRCH) {
 256 | 					result = syserror(name);
 257 | 				}
 258 | 				for(size_t k = 0; k < target_job->count; k++) {
 259 | 					target_job->procs[k].stopped = 0;
 260 | 				}
 261 | 			} else if(target_job && sig == SIGCONT) {
 262 | 				for(size_t k = 0; k < target_job->count; k++) {
 263 | 					target_job->procs[k].stopped = 0;
 264 | 				}
 265 | 			}
 266 | 		}
 267 | 		settle_signals(j, targets, target_count, sig);
 268 | 		free(targets);
 269 | 		return result;
 270 | 	}
 271 | 	if(!strcmp(name, "wait")) {
 272 | 		if(c > 2) {
 273 | 			return usage(name);
 274 | 		}
 275 | 		jobs_poll(j);
 276 | 		if(c == 2) {
 277 | 			Job *p = jobs_find(j, a[1]);
 278 | 			if(!p) {
 279 | 				error(name, "not a child job");
 280 | 				return 127;
 281 | 			}
 282 | 			return jobs_wait(j, p, 0);
 283 | 		}
 284 | 		Job *p = j->head;
 285 | 		while(p) {
 286 | 			Job *next = p->next;
 287 | 			if(job_state(p) != 1) {
 288 | 				(void)jobs_wait(j, p, 0);
 289 | 			}
 290 | 			p = next;
 291 | 		}
 292 | 		return 0;
 293 | 	}
 294 | 	return 127;
 295 | }
```

### history.c: history_add — строка 6

Убирает завершающий newline, пропускает пустую/пробельную строку и подряд идущий дубликат. Копирует строку. До 500 расширяет массив, затем удаляет самую старую и сдвигает остальные. История только в памяти текущего запуска.

Исходник: [src/history.c](src/history.c). Номера слева — номера строк файла, не часть C.
```text
   6 | int history_add(History *h, const char *text) {
   7 | 	size_t length = strlen(text);
   8 | 	if(length && text[length - 1] == '\n') {
   9 | 		length--;
  10 | 	}
  11 | 	size_t i = 0;
  12 | 	while(i < length && isspace((unsigned char)text[i])) {
  13 | 		i++;
  14 | 	}
  15 | 	if(i == length) {
  16 | 		return 0;
  17 | 	}
  18 | 	if(h->count && strlen(h->items[h->count - 1]) == length &&
  19 | 	   !memcmp(h->items[h->count - 1], text, length)) {
  20 | 		return 0;
  21 | 	}
  22 | 	char *item = malloc(length + 1);
  23 | 	if(!item) {
  24 | 		return -1;
  25 | 	}
  26 | 	memcpy(item, text, length);
  27 | 	item[length] = 0;
  28 | 	if(h->count < HISTORY_LIMIT) {
  29 | 		char **items = realloc(h->items, (h->count + 1) * sizeof(*items));
  30 | 		if(!items) {
  31 | 			free(item);
  32 | 			return -1;
  33 | 		}
  34 | 		h->items = items;
  35 | 	} else {
  36 | 		free(h->items[0]);
  37 | 		memmove(h->items, h->items + 1, (h->count - 1) * sizeof(*h->items));
  38 | 		h->count--;
  39 | 	}
  40 | 	h->items[h->count++] = item;
  41 | 	return 0;
  42 | }
```

### history.c: history_get — строка 43

Возвращает строку при корректном индексе, иначе NULL. Адрес заимствован: отдельно освобождать его нельзя.

Исходник: [src/history.c](src/history.c). Номера слева — номера строк файла, не часть C.
```text
  43 | const char *history_get(const History *h, size_t index) {
  44 | 	return h && index < h->count ? h->items[index] : NULL;
  45 | }
```

### history.c: history_free — строка 46

Освобождает строки/массив, обнуляет структуру.

Исходник: [src/history.c](src/history.c). Номера слева — номера строк файла, не часть C.
```text
  46 | void history_free(History *h) {
  47 | 	for(size_t i = 0; i < h->count; i++) {
  48 | 		free(h->items[i]);
  49 | 	}
  50 | 	free(h->items);
  51 | 	*h = (History){0};
  52 | }
```

### completion.c: separator — строка 8

Проверяет ненулевой разделитель слова. Проверка c нужна: strchr способен найти завершающий ноль.

Исходник: [src/completion.c](src/completion.c). Номера слева — номера строк файла, не часть C.
```text
   8 | static int separator(char c) {
   9 | 	return c && strchr(" \t\n|&;()<>", c) != NULL;
  10 | }
```

### completion.c: word_start — строка 12

Проходит до курсора, отслеживает кавычки, экранирование и комментарий. После настоящего разделителя обновляет начало. В комментарии Tab не подставляет файлы.

Исходник: [src/completion.c](src/completion.c). Номера слева — номера строк файла, не часть C.
```text
  12 | static size_t word_start(const char *s, size_t cursor, int *comment) {
  13 | 	size_t start = 0;
  14 | 	char quote = 0;
  15 | 	*comment = 0;
  16 | 	for(size_t i = 0; i < cursor; i++) {
  17 | 		char c = s[i];
  18 | 		if(*comment) {
  19 | 			if(c == '\n') {
  20 | 				*comment = 0;
  21 | 				start = i + 1;
  22 | 			}
  23 | 			continue;
  24 | 		}
  25 | 		if(quote) {
  26 | 			if(c == quote) {
  27 | 				quote = 0;
  28 | 			} else if(quote == '"' && c == '\\' && i + 1 < cursor && strchr("\"\\\n", s[i + 1])) {
  29 | 				i++;
  30 | 			}
  31 | 		} else if(c == '\\' && i + 1 < cursor) {
  32 | 			i++;
  33 | 		} else if(c == '\'' || c == '"') {
  34 | 			quote = c;
  35 | 		} else if(c == '#' && i == start) {
  36 | 			*comment = 1;
  37 | 		} else if(separator(c)) {
  38 | 			start = i + 1;
  39 | 		}
  40 | 	}
  41 | 	return start;
  42 | }
```

### completion.c: word_end — строка 43

От начала идёт до незащищённого разделителя с учётом кавычек. Позволяет заменить всё слово при курсоре в середине.

Исходник: [src/completion.c](src/completion.c). Номера слева — номера строк файла, не часть C.
```text
  43 | static size_t word_end(const char *s, size_t start) {
  44 | 	char quote = 0;
  45 | 	size_t i = start;
  46 | 	for(; s[i]; i++) {
  47 | 		char c = s[i];
  48 | 		if(quote) {
  49 | 			if(c == quote) {
  50 | 				quote = 0;
  51 | 			} else if(quote == '"' && c == '\\' && s[i + 1] && strchr("\"\\\n", s[i + 1])) {
  52 | 				i++;
  53 | 			}
  54 | 		} else if(c == '\\' && s[i + 1]) {
  55 | 			i++;
  56 | 		} else if(c == '\'' || c == '"') {
  57 | 			quote = c;
  58 | 		} else if(separator(c)) {
  59 | 			break;
  60 | 		}
  61 | 	}
  62 | 	return i;
  63 | }
```

### completion.c: decode — строка 64

Снимает синтаксические кавычки/разрешённые черты, удаляет продолжения строки и возвращает буквальный префикс для поиска. Это не исполнение подстановок.

Исходник: [src/completion.c](src/completion.c). Номера слева — номера строк файла, не часть C.
```text
  64 | static char *decode(const char *s, size_t start, size_t end) {
  65 | 	char *word = malloc(end - start + 1);
  66 | 	if(!word) {
  67 | 		return NULL;
  68 | 	}
  69 | 	size_t n = 0;
  70 | 	char quote = 0;
  71 | 	for(size_t i = start; i < end; i++) {
  72 | 		char c = s[i];
  73 | 		if(quote) {
  74 | 			if(c == quote) {
  75 | 				quote = 0;
  76 | 				continue;
  77 | 			}
  78 | 			if(quote == '"' && c == '\\' && i + 1 < end && strchr("\"\\\n", s[i + 1])) {
  79 | 				c = s[++i];
  80 | 				if(c == '\n') {
  81 | 					continue;
  82 | 				}
  83 | 			}
  84 | 		} else if(c == '\'' || c == '"') {
  85 | 			quote = c;
  86 | 			continue;
  87 | 		} else if(c == '\\' && i + 1 < end) {
  88 | 			c = s[++i];
  89 | 			if(c == '\n') {
  90 | 				continue;
  91 | 			}
  92 | 		}
  93 | 		word[n++] = c;
  94 | 	}
  95 | 	word[n] = 0;
  96 | 	return word;
  97 | }
```

### completion.c: encode — строка 98

Если в имени есть специальные символы, заключает его в одинарные кавычки и отдельно кодирует внутренние кавычки. Добавляет пробел при завершённом файле. Имя с пробелом/; не становится несколькими командами.

Исходник: [src/completion.c](src/completion.c). Номера слева — номера строк файла, не часть C.
```text
  98 | static char *encode(const char *word, size_t length, int space) {
  99 | 	int quote = !*word;
 100 | 	for(const unsigned char *p = (const unsigned char *)word; *p; p++) {
 101 | 		if(*p < 32 || *p == 127 || strchr(" \t\n|&;()<>'\"\\$`*?[]{}~#=", *p)) {
 102 | 			quote = 1;
 103 | 		}
 104 | 	}
 105 | 	size_t n = 0;
 106 | 	char *out = malloc(length * 4 + 4);
 107 | 	if(!out) {
 108 | 		return NULL;
 109 | 	}
 110 | 	if(quote) {
 111 | 		out[n++] = '\'';
 112 | 	}
 113 | 	for(size_t i = 0; i < length; i++) {
 114 | 		if(quote && word[i] == '\'') {
 115 | 			memcpy(out + n, "'\\''", 4);
 116 | 			n += 4;
 117 | 		} else {
 118 | 			out[n++] = word[i];
 119 | 		}
 120 | 	}
 121 | 	if(quote) {
 122 | 		out[n++] = '\'';
 123 | 	}
 124 | 	if(space) {
 125 | 		out[n++] = ' ';
 126 | 	}
 127 | 	out[n] = 0;
 128 | 	return out;
 129 | }
```

### completion.c: compare — строка 130

Приводит адреса элементов qsort к указателям на строки и сравнивает strcmp.

Исходник: [src/completion.c](src/completion.c). Номера слева — номера строк файла, не часть C.
```text
 130 | static int compare(const void *a, const void *b) {
 131 | 	return strcmp(*(const char *const *)a, *(const char *const *)b);
 132 | }
```

### completion.c: completion_free — строка 133

Освобождает все matches, массив, replacement и обнуляет результат.

Исходник: [src/completion.c](src/completion.c). Номера слева — номера строк файла, не часть C.
```text
 133 | void completion_free(Completion *r) {
 134 | 	for(size_t i = 0; i < r->count; i++) {
 135 | 		free(r->matches[i]);
 136 | 	}
 137 | 	free(r->matches);
 138 | 	free(r->replacement);
 139 | 	*r = (Completion){0};
 140 | }
```

### completion.c: completion_find — строка 141

1. Проверяет курсор, границы слова/комментарий. Декодирует префикс до курсора.
2. По последнему '/' отделяет каталог; без '/' берёт '.'. Открывает каталог и читает readdir.
3. Пропускает . и .., скрытые без начальной точки, несовпадения. fstatat определяет каталоги, им добавляется '/'.
4. Закрывает каталог, сортирует matches, вычисляет общий префикс. Границу внутри UTF-8 отодвигает к началу целой буквы.
5. Для единственного совпадения/удлинённого префикса формирует replacement через encode. Обычному завершённому файлу добавляет пробел.
6. При ошибке освобождает результат и возвращает -1. По PATH команды не ищет — дополняет пути файлов.

Исходник: [src/completion.c](src/completion.c). Номера слева — номера строк файла, не часть C.
```text
 141 | int completion_find(const char *line, size_t cursor, Completion *r) {
 142 | 	*r = (Completion){0};
 143 | 	if(cursor > strlen(line)) {
 144 | 		errno = EINVAL;
 145 | 		return -1;
 146 | 	}
 147 | 	int comment;
 148 | 	r->start = word_start(line, cursor, &comment);
 149 | 	if(comment) {
 150 | 		return 0;
 151 | 	}
 152 | 	r->end = word_end(line, r->start);
 153 | 	char *prefix = decode(line, r->start, cursor);
 154 | 	if(!prefix) {
 155 | 		return -1;
 156 | 	}
 157 | 	char *slash = strrchr(prefix, '/');
 158 | 	size_t path_length = slash ? (size_t)(slash - prefix + 1) : 0;
 159 | 	const char *base = prefix + path_length;
 160 | 	char *directory = malloc(path_length + 2);
 161 | 	if(!directory) {
 162 | 		free(prefix);
 163 | 		return -1;
 164 | 	}
 165 | 	if(path_length) {
 166 | 		memcpy(directory, prefix, path_length);
 167 | 		directory[path_length] = 0;
 168 | 	} else {
 169 | 		strcpy(directory, ".");
 170 | 	}
 171 | 	DIR *dir = opendir(directory);
 172 | 	free(directory);
 173 | 	if(!dir) {
 174 | 		int e = errno;
 175 | 		free(prefix);
 176 | 		errno = e;
 177 | 		return -1;
 178 | 	}
 179 | 	int saved_error = 0;
 180 | 	for(;;) {
 181 | 		errno = 0;
 182 | 		struct dirent *entry = readdir(dir);
 183 | 		if(!entry) {
 184 | 			saved_error = errno;
 185 | 			break;
 186 | 		}
 187 | 		const char *name = entry->d_name;
 188 | 		if(!strcmp(name, ".") || !strcmp(name, "..")) {
 189 | 			continue;
 190 | 		}
 191 | 		if(name[0] == '.' && base[0] != '.') {
 192 | 			continue;
 193 | 		}
 194 | 		if(strncmp(name, base, strlen(base))) {
 195 | 			continue;
 196 | 		}
 197 | 		struct stat info;
 198 | 		int isdir = 0;
 199 | 		if(fstatat(dirfd(dir), name, &info, 0) == 0) {
 200 | 			isdir = S_ISDIR(info.st_mode);
 201 | 		}
 202 | 
 203 | 		char *match = malloc(strlen(name) + 2);
 204 | 		if(!match) {
 205 | 			saved_error = ENOMEM;
 206 | 			break;
 207 | 		}
 208 | 		strcpy(match, name);
 209 | 		if(isdir) {
 210 | 			strcat(match, "/");
 211 | 		}
 212 | 		char **matches = realloc(r->matches, (r->count + 1) * sizeof(*matches));
 213 | 		if(!matches) {
 214 | 			free(match);
 215 | 			saved_error = ENOMEM;
 216 | 			break;
 217 | 		}
 218 | 		r->matches = matches;
 219 | 		r->matches[r->count++] = match;
 220 | 	}
 221 | 	if(closedir(dir) < 0 && !saved_error) {
 222 | 		saved_error = errno;
 223 | 	}
 224 | 	if(!saved_error && r->count) {
 225 | 		qsort(r->matches, r->count, sizeof(*r->matches), compare);
 226 | 		size_t common = strlen(r->matches[0]);
 227 | 		for(size_t i = 1; i < r->count; i++) {
 228 | 			size_t j = 0;
 229 | 			while(j < common && r->matches[0][j] == r->matches[i][j]) {
 230 | 				j++;
 231 | 			}
 232 | 			common = j;
 233 | 		}
 234 | 
 235 | 		// не обрезаем многобайтовую букву посередине
 236 | 		while(common && ((unsigned char)r->matches[0][common] & 0xc0) == 0x80) {
 237 | 			common--;
 238 | 		}
 239 | 		if(r->count == 1 || common > strlen(base)) {
 240 | 			char *word = malloc(path_length + common + 1);
 241 | 			if(!word) {
 242 | 				saved_error = ENOMEM;
 243 | 			} else {
 244 | 				memcpy(word, prefix, path_length);
 245 | 				memcpy(word + path_length, r->matches[0], common);
 246 | 				word[path_length + common] = 0;
 247 | 				int space = r->count == 1 && path_length + common > 0 &&
 248 | 							word[path_length + common - 1] != '/' && line[r->end] != ' ' &&
 249 | 							line[r->end] != '\t';
 250 | 				r->replacement = encode(word, path_length + common, space);
 251 | 				free(word);
 252 | 				if(!r->replacement) {
 253 | 					saved_error = ENOMEM;
 254 | 				}
 255 | 			}
 256 | 		}
 257 | 	}
 258 | 	free(prefix);
 259 | 	if(saved_error) {
 260 | 		completion_free(r);
 261 | 		errno = saved_error;
 262 | 		return -1;
 263 | 	}
 264 | 	return 0;
 265 | }
```

### editor.c: event — строка 20

Помечает resize или сигнал, сохраняя errno. Перерисовка происходит в обычном цикле, не в обработчике.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
  20 | static void event(int sig) {
  21 | 	int saved = errno;
  22 | 	if(sig == SIGWINCH) {
  23 | 		resized = 1;
  24 | 	} else if(!pending_signal || pending_signal == SIGINT) {
  25 | 		pending_signal = sig;
  26 | 	}
  27 | 	errno = saved;
  28 | }
```

### editor.c: output — строка 36

Пишет все n байтов с учётом частичной записи/EINTR. Двигает адрес и уменьшает остаток, при другой ошибке возвращает -1.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
  36 | static int output(int fd, const char *s, size_t n) {
  37 | 	while(n) {
  38 | 		ssize_t written = write(fd, s, n);
  39 | 		if(written < 0 && errno == EINTR) {
  40 | 			continue;
  41 | 		}
  42 | 		if(written <= 0) {
  43 | 			return -1;
  44 | 		}
  45 | 		s += written;
  46 | 		n -= (size_t)written;
  47 | 	}
  48 | 	return 0;
  49 | }
```

### editor.c: puts_fd — строка 50

Передаёт output строку и strlen, не печатая завершающий ноль.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
  50 | static int puts_fd(int fd, const char *s) {
  51 | 	return output(fd, s, strlen(s));
  52 | }
```

### editor.c: previous — строка 53

Отступает на байт, затем назад через UTF-8 продолжения 10xxxxxx до начала предыдущего символа. В начале возвращает 0.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
  53 | static size_t previous(const char *s, size_t pos) {
  54 | 	if(!pos) {
  55 | 		return 0;
  56 | 	}
  57 | 	pos--;
  58 | 	while(pos && ((unsigned char)s[pos] & 0xc0) == 0x80) {
  59 | 		pos--;
  60 | 	}
  61 | 	return pos;
  62 | }
```

### editor.c: following — строка 63

Шагает вперёд и пропускает UTF-8 продолжения. На нулевом конце остаётся на месте.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
  63 | static size_t following(const char *s, size_t pos) {
  64 | 	if(!s[pos]) {
  65 | 		return pos;
  66 | 	}
  67 | 	pos++;
  68 | 	while(((unsigned char)s[pos] & 0xc0) == 0x80) {
  69 | 		pos++;
  70 | 	}
  71 | 	return pos;
  72 | }
```

### editor.c: glyph — строка 74

Управляющие байты показывает как \n/^C и подобные обозначения. Обычный текст декодирует mbrtowc, ширину считает wcwidth; неверный фрагмент заменяет '?'. Отдельно возвращает длину вывода, прочитанные байты и колонки — это разные величины.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
  74 | static size_t glyph(const char *s, char visible[16], size_t *bytes, size_t *columns) {
  75 | 	unsigned char c = (unsigned char)*s;
  76 | 	if(c < 32 || c == 127) {
  77 | 		visible[0] = c == '\n' || c == '\t' || c == '\r' ? '\\' : '^';
  78 | 		if(c == '\n') {
  79 | 			visible[1] = 'n';
  80 | 		} else if(c == '\t') {
  81 | 			visible[1] = 't';
  82 | 		} else if(c == '\r') {
  83 | 			visible[1] = 'r';
  84 | 		} else if(c == 127) {
  85 | 			visible[1] = '?';
  86 | 		} else {
  87 | 			visible[1] = (char)(c + 64);
  88 | 		}
  89 | 		*bytes = 1;
  90 | 		*columns = 2;
  91 | 		return 2;
  92 | 	}
  93 | 	mbstate_t state = {0};
  94 | 	wchar_t wc;
  95 | 	size_t n = mbrtowc(&wc, s, strlen(s), &state);
  96 | 	if(n == (size_t)-1 || n == (size_t)-2 || n == 0 || n > 15 || wcwidth(wc) < 0) {
  97 | 		visible[0] = '?';
  98 | 		*bytes = 1;
  99 | 		*columns = 1;
 100 | 		return 1;
 101 | 	}
 102 | 	memcpy(visible, s, n);
 103 | 	*bytes = n;
 104 | 	*columns = (size_t)wcwidth(wc);
 105 | 	return n;
 106 | }
```

### editor.c: width_between — строка 107

Проходит диапазон через glyph, суммирует экранные колонки для положения курсора.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
 107 | static size_t width_between(const char *s, size_t start, size_t end) {
 108 | 	size_t width = 0;
 109 | 	while(start < end) {
 110 | 		char shown[16];
 111 | 		size_t bytes, columns;
 112 | 		glyph(s + start, shown, &bytes, &columns);
 113 | 		start += bytes;
 114 | 		width += columns;
 115 | 	}
 116 | 	return width;
 117 | }
```

### editor.c: visible_text — строка 118

Выводит строку порциями glyph. Управляющие байты имени файла/истории не превращаются в команды терминалу.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
 118 | static int visible_text(int fd, const char *s) {
 119 | 	while(*s) {
 120 | 		char shown[16];
 121 | 		size_t bytes, columns;
 122 | 		size_t n = glyph(s, shown, &bytes, &columns);
 123 | 		(void)columns;
 124 | 		if(output(fd, shown, n) < 0) {
 125 | 			return -1;
 126 | 		}
 127 | 		s += bytes;
 128 | 	}
 129 | 	return 0;
 130 | }
```

### editor.c: redraw — строка 131

Получает ширину окна, ограничивает приглашение и сдвигает viewport, чтобы курсор был виден. Возвращает курсор в начало, очищает строку ESC[2K, выводит видимый участок. В конце перемещает курсор в рассчитанную колонку.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
 131 | static int redraw(Line *l) {
 132 | 	struct winsize size;
 133 | 	size_t columns = 80;
 134 | 	if(ioctl(l->fd, TIOCGWINSZ, &size) == 0 && size.ws_col) {
 135 | 		columns = size.ws_col;
 136 | 	}
 137 | 
 138 | 	size_t prompt_length = strlen(l->prompt);
 139 | 	if(prompt_length + 2 > columns) {
 140 | 		prompt_length = columns > 2 ? columns - 2 : 0;
 141 | 	}
 142 | 	size_t available = columns > prompt_length + 1 ? columns - prompt_length - 1 : 1;
 143 | 	if(l->viewport > l->cursor) {
 144 | 		l->viewport = l->cursor;
 145 | 	}
 146 | 	while(l->viewport < l->cursor && width_between(l->text, l->viewport, l->cursor) >= available) {
 147 | 		l->viewport = following(l->text, l->viewport);
 148 | 	}
 149 | 	if(puts_fd(l->fd, "\r\033[2K") < 0 || output(l->fd, l->prompt, prompt_length) < 0) {
 150 | 		return -1;
 151 | 	}
 152 | 	size_t used = 0, i = l->viewport;
 153 | 	while(i < l->length) {
 154 | 		char shown[16];
 155 | 		size_t bytes, width;
 156 | 		size_t n = glyph(l->text + i, shown, &bytes, &width);
 157 | 		if(used + width > available) {
 158 | 			break;
 159 | 		}
 160 | 		if(output(l->fd, shown, n) < 0) {
 161 | 			return -1;
 162 | 		}
 163 | 		used += width;
 164 | 		i += bytes;
 165 | 	}
 166 | 	size_t position = prompt_length + width_between(l->text, l->viewport, l->cursor);
 167 | 	char movement[64];
 168 | 	snprintf(movement, sizeof(movement), "\r\033[%zuC", position);
 169 | 	return position ? puts_fd(l->fd, movement) : puts_fd(l->fd, "\r");
 170 | }
```

### editor.c: replace — строка 171

Проверяет переполнение, выделяет новый буфер: старое начало + вставка + хвост с '\0'. Освобождает старый, обновляет длину и курсор. Пустая вставка удаляет, start=end вставляет без удаления.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
 171 | static int replace(Line *l, size_t start, size_t end, const char *text, size_t length) {
 172 | 	if(length > SIZE_MAX - l->length - 1) {
 173 | 		errno = ENOMEM;
 174 | 		return -1;
 175 | 	}
 176 | 	size_t new_length = l->length - (end - start) + length;
 177 | 	char *p = malloc(new_length + 1);
 178 | 	if(!p) {
 179 | 		return -1;
 180 | 	}
 181 | 	memcpy(p, l->text, start);
 182 | 	memcpy(p + start, text, length);
 183 | 	memcpy(p + start + length, l->text + end, l->length - end + 1);
 184 | 	free(l->text);
 185 | 	l->text = p;
 186 | 	l->length = new_length;
 187 | 	l->cursor = start + length;
 188 | 	return 0;
 189 | }
```

### editor.c: set_line — строка 190

Сбрасывает viewport и заменяет всю строку. Используется для истории/черновика.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
 190 | static int set_line(Line *l, const char *text) {
 191 | 	l->viewport = 0;
 192 | 	return replace(l, 0, l->length, text, strlen(text));
 193 | }
```

### editor.c: byte_read — строка 195

poll ждёт готовность, read читает байт. Результаты: 1 байт, 0 тайм-аут, -2 EINTR, -3 EOF, -1 ошибка. Это внутренние коды редактора.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
 195 | static int byte_read(int fd, unsigned char *c, int timeout) {
 196 | 	struct pollfd p = {fd, POLLIN, 0};
 197 | 	int ready = poll(&p, 1, timeout);
 198 | 	if(ready < 0) {
 199 | 		return errno == EINTR ? -2 : -1;
 200 | 	}
 201 | 	if(!ready) {
 202 | 		return 0;
 203 | 	}
 204 | 	ssize_t n = read(fd, c, 1);
 205 | 	if(n < 0) {
 206 | 		return errno == EINTR ? -2 : -1;
 207 | 	}
 208 | 	return n ? 1 : -3;
 209 | }
```

### editor.c: escape_key — строка 211

После ESC ограниченно ждёт продолжение. Распознаёт стрелки/Home/End/Delete, остальное — KEY_NONE. Одиночный ESC не приводит к бесконечному ожиданию.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
 211 | static int escape_key(int fd) {
 212 | 	unsigned char c;
 213 | 	int r = byte_read(fd, &c, 60);
 214 | 	if(r <= 0) {
 215 | 		return r == -1 || r == -3 ? -1 : KEY_NONE;
 216 | 	}
 217 | 	if(c != '[' && c != 'O') {
 218 | 		return KEY_NONE;
 219 | 	}
 220 | 	char sequence[32];
 221 | 	size_t n = 0;
 222 | 	while(n + 1 < sizeof(sequence)) {
 223 | 		r = byte_read(fd, &c, 60);
 224 | 		if(r <= 0) {
 225 | 			return r == -1 || r == -3 ? -1 : KEY_NONE;
 226 | 		}
 227 | 		sequence[n++] = (char)c;
 228 | 		if(c >= 0x40 && c <= 0x7e) {
 229 | 			break;
 230 | 		}
 231 | 	}
 232 | 	sequence[n] = 0;
 233 | 	if(!strcmp(sequence, "A")) {
 234 | 		return KEY_UP;
 235 | 	}
 236 | 	if(!strcmp(sequence, "B")) {
 237 | 		return KEY_DOWN;
 238 | 	}
 239 | 	if(!strcmp(sequence, "C")) {
 240 | 		return KEY_RIGHT;
 241 | 	}
 242 | 	if(!strcmp(sequence, "D")) {
 243 | 		return KEY_LEFT;
 244 | 	}
 245 | 	if(!strcmp(sequence, "H") || !strcmp(sequence, "1~") || !strcmp(sequence, "7~")) {
 246 | 		return KEY_HOME;
 247 | 	}
 248 | 	if(!strcmp(sequence, "F") || !strcmp(sequence, "4~") || !strcmp(sequence, "8~")) {
 249 | 		return KEY_END;
 250 | 	}
 251 | 	if(!strcmp(sequence, "3~")) {
 252 | 		return KEY_DELETE;
 253 | 	}
 254 | 	return KEY_NONE;
 255 | }
```

### editor.c: complete — строка 256

Вызывает completion_find, применяет replacement, показывает до 100 вариантов и число оставшихся. Нет совпадений — звуковой сигнал. Результат всегда освобождает.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
 256 | static int complete(Line *l) {
 257 | 	Completion result;
 258 | 	if(completion_find(l->text, l->cursor, &result) < 0) {
 259 | 		int saved = errno;
 260 | 		if(puts_fd(l->fd, "\nmysh: completion: ") < 0 || visible_text(l->fd, strerror(saved)) < 0 ||
 261 | 		   puts_fd(l->fd, "\n") < 0) {
 262 | 			return -1;
 263 | 		}
 264 | 		return 0;
 265 | 	}
 266 | 	int status = 0;
 267 | 	if(result.replacement) {
 268 | 		status =
 269 | 			replace(l, result.start, result.end, result.replacement, strlen(result.replacement));
 270 | 	}
 271 | 	if(!status && result.count > 1) {
 272 | 		status = puts_fd(l->fd, "\nMatches:\n");
 273 | 
 274 | 		size_t shown = result.count < 100 ? result.count : 100;
 275 | 		for(size_t i = 0; !status && i < shown; i++) {
 276 | 			if(puts_fd(l->fd, "  ") < 0 || visible_text(l->fd, result.matches[i]) < 0 ||
 277 | 			   puts_fd(l->fd, "\n") < 0) {
 278 | 				status = -1;
 279 | 			}
 280 | 		}
 281 | 		if(!status && result.count > shown) {
 282 | 			char message[100];
 283 | 			snprintf(message, sizeof(message), "... %zu more; type a longer prefix\n",
 284 | 					 result.count - shown);
 285 | 			status = puts_fd(l->fd, message);
 286 | 		}
 287 | 	} else if(!status && !result.count) {
 288 | 		status = puts_fd(l->fd, "\a");
 289 | 	}
 290 | 	completion_free(&result);
 291 | 	return status;
 292 | }
```

### editor.c: terminal_set — строка 293

Устанавливает termios через TCSANOW, повторяя при EINTR. Используется и для включения режима, и для восстановления.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
 293 | static int terminal_set(int fd, const struct termios *settings) {
 294 | 	int result;
 295 | 	do {
 296 | 		result = tcsetattr(fd, TCSANOW, settings);
 297 | 	} while(result < 0 && errno == EINTR);
 298 | 	return result;
 299 | }
```

### editor.c: editor_readline — строка 300

1. Обнуляет выходы, открывает /dev/tty, сохраняет termios и обработчики. Создаёт Line и индекс истории; draft пока NULL.
2. Ставит временные обработчики. Отключает ICANON/ECHO: ввод без Enter, вывод вручную. ISIG отключён в редакторе: Ctrl+C — байт 3. IXON отключён, чтобы Ctrl+S не заморозил вывод. VMIN=1, VTIME=0.
3. Создаёт пустой текст, рисует приглашение. В цикле tick собирает фоновые события; сигналы и resize проверяются до чтения.
4. Читает с тайм-аутом 100 мс. ESC разбирается отдельно. Enter добавляет newline и отдаёт владение буфером через line, обнуляя l.text.
5. Ctrl+C/Z отменяют ввод, Ctrl+D на пустом — EOF. Стрелка вверх сначала сохраняет draft, затем выбирает историю. Вниз после последней записи возвращает draft.
6. Left/Right двигают по UTF-8; Home/End и Ctrl+A/E — к краям. Backspace/Delete удаляют символ, Ctrl+U/K — начало/хвост. Tab дополняет. Печатный байт вставляется, строка перерисовывается.
7. Общий finish восстанавливает termios/обработчики, закрывает tty и освобождает непереданные буферы. При ошибке очищает результат. Перед запуском команды терминал снова обычный.

Исходник: [src/editor.c](src/editor.c). Номера слева — номера строк файла, не часть C.
```text
 300 | int editor_readline(const char *prompt, const History *history, char **line, int *signal_number,
 301 | 					void (*tick)(void *), void *context) {
 302 | 	*line = NULL;
 303 | 	*signal_number = 0;
 304 | 	int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
 305 | 	if(fd < 0) {
 306 | 		return EDITOR_ERROR;
 307 | 	}
 308 | 	struct termios saved, raw;
 309 | 	if(tcgetattr(fd, &saved) < 0) {
 310 | 		int e = errno;
 311 | 		close(fd);
 312 | 		errno = e;
 313 | 		return EDITOR_ERROR;
 314 | 	}
 315 | 	const int signals[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGWINCH};
 316 | 	struct sigaction previous_actions[sizeof(signals) / sizeof(*signals)];
 317 | 	size_t installed = 0;
 318 | 	int active = 0, result = EDITOR_ERROR, failure = 0;
 319 | 	Line l = {.fd = fd, .prompt = prompt};
 320 | 	char *draft = NULL;
 321 | 	size_t selected = history ? history->count : 0;
 322 | 	pending_signal = 0;
 323 | 	resized = 0;
 324 | 	struct sigaction action = {0};
 325 | 	action.sa_handler = event;
 326 | 	if(sigemptyset(&action.sa_mask) < 0) {
 327 | 		goto finish;
 328 | 	}
 329 | 	for(; installed < sizeof(signals) / sizeof(*signals); installed++) {
 330 | 		if(sigaction(signals[installed], &action, &previous_actions[installed]) < 0) {
 331 | 			goto finish;
 332 | 		}
 333 | 	}
 334 | 	raw = saved;
 335 | 	raw.c_lflag &= (tcflag_t) ~(ICANON | ECHO | ECHONL | IEXTEN | ISIG);
 336 | 	raw.c_iflag &= (tcflag_t) ~(IXON | ICRNL | INLCR | IGNCR);
 337 | 	raw.c_cc[VMIN] = 1;
 338 | 	raw.c_cc[VTIME] = 0;
 339 | 	if(terminal_set(fd, &raw) < 0) {
 340 | 		goto finish;
 341 | 	}
 342 | 	active = 1;
 343 | 	l.text = malloc(1);
 344 | 	if(!l.text) {
 345 | 		goto finish;
 346 | 	}
 347 | 	l.text[0] = 0;
 348 | 	if(redraw(&l) < 0) {
 349 | 		goto finish;
 350 | 	}
 351 | 	for(;;) {
 352 | 		if(tick) {
 353 | 			tick(context);
 354 | 		}
 355 | 		if(pending_signal) {
 356 | 			*signal_number = pending_signal;
 357 | 			result = pending_signal == SIGINT ? EDITOR_CANCEL : EDITOR_SIGNAL;
 358 | 			if(puts_fd(fd, "\n") < 0) {
 359 | 				result = EDITOR_ERROR;
 360 | 			}
 361 | 			break;
 362 | 		}
 363 | 		if(resized) {
 364 | 			resized = 0;
 365 | 			if(redraw(&l) < 0) {
 366 | 				break;
 367 | 			}
 368 | 		}
 369 | 		unsigned char c;
 370 | 
 371 | 		// иногда возвращаемся в цикл даже без клавиши, чтобы проверить сигналы
 372 | 		int r = byte_read(fd, &c, 100);
 373 | 		if(r == -2 || r == 0) {
 374 | 			continue;
 375 | 		}
 376 | 		if(r == -3) {
 377 | 			result = EDITOR_EOF;
 378 | 			break;
 379 | 		}
 380 | 		if(r < 0) {
 381 | 			break;
 382 | 		}
 383 | 		int key = c == 27 ? escape_key(fd) : c;
 384 | 		if(key < 0) {
 385 | 			break;
 386 | 		}
 387 | 		if(key == '\r' || key == '\n') {
 388 | 			if(replace(&l, l.length, l.length, "\n", 1) < 0) {
 389 | 				break;
 390 | 			}
 391 | 			if(puts_fd(fd, "\n") < 0) {
 392 | 				break;
 393 | 			}
 394 | 			*line = l.text;
 395 | 			l.text = NULL;
 396 | 			result = EDITOR_LINE;
 397 | 			break;
 398 | 		}
 399 | 		if(key == 3 || key == 26) {
 400 | 			if(puts_fd(fd, key == 3 ? "^C\n" : "^Z\n") < 0) {
 401 | 				break;
 402 | 			}
 403 | 			result = EDITOR_CANCEL;
 404 | 			break;
 405 | 		}
 406 | 		if(key == 4 && !l.length) {
 407 | 			if(puts_fd(fd, "\n") < 0) {
 408 | 				break;
 409 | 			}
 410 | 			result = EDITOR_EOF;
 411 | 			break;
 412 | 		}
 413 | 		if(key == KEY_UP || key == KEY_DOWN) {
 414 | 			if(history && history->count) {
 415 | 				if(key == KEY_UP && selected) {
 416 | 					if(selected == history->count) {
 417 | 						free(draft);
 418 | 						draft = strdup(l.text);
 419 | 						if(!draft) {
 420 | 							break;
 421 | 						}
 422 | 					}
 423 | 					selected--;
 424 | 					if(set_line(&l, history_get(history, selected)) < 0) {
 425 | 						break;
 426 | 					}
 427 | 				} else if(key == KEY_DOWN && selected < history->count) {
 428 | 					selected++;
 429 | 					if(set_line(&l, selected == history->count
 430 | 										? draft
 431 | 										: history_get(history, selected)) < 0) {
 432 | 						break;
 433 | 					}
 434 | 				}
 435 | 			}
 436 | 		} else if(key == KEY_LEFT) {
 437 | 			l.cursor = previous(l.text, l.cursor);
 438 | 		} else if(key == KEY_RIGHT) {
 439 | 			l.cursor = following(l.text, l.cursor);
 440 | 		} else if(key == KEY_HOME || key == 1) {
 441 | 			l.cursor = 0;
 442 | 			l.viewport = 0;
 443 | 		} else if(key == KEY_END || key == 5) {
 444 | 			l.cursor = l.length;
 445 | 		} else if(key == 127 || key == 8) {
 446 | 			if(l.cursor && replace(&l, previous(l.text, l.cursor), l.cursor, "", 0) < 0) {
 447 | 				break;
 448 | 			}
 449 | 		} else if(key == KEY_DELETE || key == 4) {
 450 | 			if(l.cursor < l.length &&
 451 | 			   replace(&l, l.cursor, following(l.text, l.cursor), "", 0) < 0) {
 452 | 				break;
 453 | 			}
 454 | 		} else if(key == 21) {
 455 | 			if(replace(&l, 0, l.cursor, "", 0) < 0) {
 456 | 				break;
 457 | 			}
 458 | 		} else if(key == 11) {
 459 | 			if(replace(&l, l.cursor, l.length, "", 0) < 0) {
 460 | 				break;
 461 | 			}
 462 | 		} else if(key == '\t') {
 463 | 			if(complete(&l) < 0) {
 464 | 				break;
 465 | 			}
 466 | 		} else if(key >= 32 && key < 256) {
 467 | 			char byte = (char)key;
 468 | 			if(replace(&l, l.cursor, l.cursor, &byte, 1) < 0) {
 469 | 				break;
 470 | 			}
 471 | 		} else if(key != KEY_NONE && puts_fd(fd, "\a") < 0) {
 472 | 			break;
 473 | 		}
 474 | 		if(redraw(&l) < 0) {
 475 | 			break;
 476 | 		}
 477 | 	}
 478 | finish:
 479 | 	failure = errno;
 480 | 	if(active && terminal_set(fd, &saved) < 0) {
 481 | 		failure = errno;
 482 | 		result = EDITOR_ERROR;
 483 | 	}
 484 | 	while(installed) {
 485 | 		installed--;
 486 | 		if(sigaction(signals[installed], &previous_actions[installed], NULL) < 0) {
 487 | 			failure = errno;
 488 | 			result = EDITOR_ERROR;
 489 | 		}
 490 | 	}
 491 | 	if(close(fd) < 0) {
 492 | 		failure = errno;
 493 | 		result = EDITOR_ERROR;
 494 | 	}
 495 | 	free(l.text);
 496 | 	free(draft);
 497 | 	if(result == EDITOR_ERROR) {
 498 | 		free(*line);
 499 | 		*line = NULL;
 500 | 	}
 501 | 	errno = failure;
 502 | 	return result;
 503 | }
```

### main.c: input_tick — строка 17

Приводит void *context к Shell * и вызывает jobs_poll. Редактор благодаря callback не зависит напрямую от таблицы заданий.

Исходник: [src/main.c](src/main.c). Номера слева — номера строк файла, не часть C.
```text
  17 | static void input_tick(void *context) {
  18 | 	Shell *sh = context;
  19 | 	jobs_poll(&sh->jobs);
  20 | }
```

### main.c: read_line — строка 22

1. С терминалом вызывает editor_readline, переводит отмену в статус 130, завершающий сигнал — в 128+номер.
2. Без терминала ждёт stdin через poll, параллельно собирает детей. Читает по байту: не забирает заранее данные, которые может читать будущий cat.
3. EOF без текста — 0, с накопленным текстом завершает строку. NUL — ошибка. Буфер удваивается по мере необходимости; '\0' завершает строку, out получает адрес, возврат 1 означает успех.

Исходник: [src/main.c](src/main.c). Номера слева — номера строк файла, не часть C.
```text
  22 | static int read_line(Shell *sh, char **out, const char *prompt, const History *history) {
  23 | 	if(sh->jobs.interactive) {
  24 | 		int sig = 0;
  25 | 		int r = editor_readline(prompt, history, out, &sig, input_tick, sh);
  26 | 		if(r == EDITOR_CANCEL) {
  27 | 			sh->status = 130;
  28 | 			return -2;
  29 | 		}
  30 | 		if(r == EDITOR_SIGNAL) {
  31 | 			sh->exiting = 1;
  32 | 			sh->exit_code = 128 + sig;
  33 | 			return 0;
  34 | 		}
  35 | 		return r;
  36 | 	}
  37 | 	size_t n = 0, cap = 128;
  38 | 	char *s = mem(cap);
  39 | 	for(;;) {
  40 | 		if(signals_child_changed()) {
  41 | 			jobs_poll(&sh->jobs);
  42 | 		}
  43 | 		int sig = signals_interrupt();
  44 | 		if(sig && sh->jobs.interactive) {
  45 | 			if(tcflush(0, TCIFLUSH) < 0) {
  46 | 				syserror("tcflush");
  47 | 			}
  48 | 			free(s);
  49 | 			sh->status = 128 + sig;
  50 | 			return -2;
  51 | 		}
  52 | 		struct pollfd p = {STDIN_FILENO, POLLIN, 0};
  53 | 		int ready = poll(&p, 1, 100);
  54 | 		if(ready < 0) {
  55 | 			if(errno == EINTR) {
  56 | 				jobs_poll(&sh->jobs);
  57 | 				continue;
  58 | 			}
  59 | 			free(s);
  60 | 			return -1;
  61 | 		}
  62 | 		if(!ready) {
  63 | 			jobs_poll(&sh->jobs);
  64 | 			continue;
  65 | 		}
  66 | 		char c;
  67 | 		ssize_t r = read(0, &c, 1);
  68 | 		if(r < 0) {
  69 | 			if(errno == EINTR) {
  70 | 				continue;
  71 | 			}
  72 | 			free(s);
  73 | 			return -1;
  74 | 		}
  75 | 		if(!r) {
  76 | 			if(!n) {
  77 | 				free(s);
  78 | 				*out = NULL;
  79 | 				return 0;
  80 | 			}
  81 | 			break;
  82 | 		}
  83 | 		if(!c) {
  84 | 			free(s);
  85 | 			errno = EINVAL;
  86 | 			return -1;
  87 | 		}
  88 | 		if(n + 2 > cap) {
  89 | 			cap *= 2;
  90 | 			s = resize(s, cap);
  91 | 		}
  92 | 		s[n++] = c;
  93 | 		if(c == '\n') {
  94 | 			break;
  95 | 		}
  96 | 	}
  97 | 	s[n] = 0;
  98 | 	*out = s;
  99 | 	return 1;
 100 | }
```

### main.c: process — строка 101

Полностью вызывает lex, затем parse. При ошибке выставляет syntax_error, печатает сообщение, освобождает память и возвращает 2. Иначе показывает токены/AST либо исполняет. Затем освобождает дерево и токены. Ошибка в конце логической строки не позволяет выполнить её начало.

Исходник: [src/main.c](src/main.c). Номера слева — номера строк файла, не часть C.
```text
 101 | static int process(Shell *sh, const char *text, int dump, int *syntax_error) {
 102 | 	Tokens t = lex(text);
 103 | 	if(t.error) {
 104 | 		*syntax_error = 1;
 105 | 		error("syntax", t.error);
 106 | 		tokens_free(&t);
 107 | 		return 2;
 108 | 	}
 109 | 	char *err = NULL;
 110 | 	Node *n = parse(&t, &err);
 111 | 	if(err) {
 112 | 		*syntax_error = 1;
 113 | 		error("syntax", err);
 114 | 		free(err);
 115 | 		tokens_free(&t);
 116 | 		return 2;
 117 | 	}
 118 | 	if(dump == 1) {
 119 | 		tokens_dump(&t);
 120 | 	} else if(dump == 2) {
 121 | 		node_dump(n, 0);
 122 | 	} else {
 123 | 		execute(sh, n);
 124 | 	}
 125 | 	node_free(n);
 126 | 	tokens_free(&t);
 127 | 	return dump ? 0 : sh->status;
 128 | }
```

### main.c: main — строка 129

1. Устанавливает локаль, создаёт историю, разбирает -c/--dump-tokens/--dump-ast. Неверные параметры дают 2.
2. Создаёт Shell и jobs_init. -c всегда неинтерактивен, иначе проверяется isatty(0).
3. При -c обрабатывает одну строку. Иначе цикл собирает статусы, включает сигналы приглашения, печатает уведомления и newline для случая echo -n.
4. Читает строку, обрабатывает отмену/EOF/ошибку. Предварительный lex определяет незавершённость; при корректной лексике считается баланс скобок.
5. Дочитывает here-doc, продолжения и допустимые незакрытые конструкции с '> ', склеивая строки. Предварительные токены каждый раз освобождает.
6. Возвращает сигналы из режима приглашения, сохраняет полную команду в историю, вызывает process, сохраняет статус и освобождает текст. Синтаксическая ошибка скрипта прекращает чтение.
7. При exit берёт exit_code. Перед завершением уничтожает задания, освобождает историю и возвращает код ОС.

Исходник: [src/main.c](src/main.c). Номера слева — номера строк файла, не часть C.
```text
 129 | int main(int argc, char **argv) {
 130 | 	(void)setlocale(LC_CTYPE, "");
 131 | 	History history = {0};
 132 | 	const char *command = NULL;
 133 | 	int dump = 0;
 134 | 	for(int i = 1; i < argc; i++) {
 135 | 		if(!strcmp(argv[i], "-c") && i + 1 < argc && !command) {
 136 | 			command = argv[++i];
 137 | 		} else if(!strcmp(argv[i], "--dump-tokens") && !dump) {
 138 | 			dump = 1;
 139 | 		} else if(!strcmp(argv[i], "--dump-ast") && !dump) {
 140 | 			dump = 2;
 141 | 		} else {
 142 | 			error("usage", "mysh [--dump-tokens|--dump-ast] [-c command]");
 143 | 			return 2;
 144 | 		}
 145 | 	}
 146 | 	Shell sh = {0};
 147 | 	if(jobs_init(&sh.jobs, !command && isatty(0))) {
 148 | 		return 1;
 149 | 	}
 150 | 	int status = 0, syntax_error = 0;
 151 | 	if(command) {
 152 | 		status = process(&sh, command, dump, &syntax_error);
 153 | 	} else {
 154 | 		while(!sh.exiting) {
 155 | 			jobs_poll(&sh.jobs);
 156 | 			if(sh.jobs.interactive && signals_prompt(1)) {
 157 | 				status = 1;
 158 | 				break;
 159 | 			}
 160 | 			if(sh.jobs.interactive) {
 161 | 				jobs_print(&sh.jobs, 1);
 162 | 
 163 | 				fputc('\n', stdout);
 164 | 				fflush(stdout);
 165 | 			}
 166 | 			char *line = NULL;
 167 | 			int r = read_line(&sh, &line, "mysh$ ", &history);
 168 | 			if(r == -2) {
 169 | 				status = sh.status;
 170 | 				putchar('\n');
 171 | 				continue;
 172 | 			}
 173 | 			if(r < 0) {
 174 | 				status = syserror("read");
 175 | 				break;
 176 | 			}
 177 | 			if(!r) {
 178 | 				break;
 179 | 			}
 180 | 			for(;;) {
 181 | 				Tokens t = lex(line);
 182 | 				int more = t.incomplete;
 183 | 				if(!t.error) {
 184 | 					int depth = 0;
 185 | 					for(size_t k = 0; k < t.n; k++) {
 186 | 						if(t.v[k].kind == LP) {
 187 | 							depth++;
 188 | 						}
 189 | 						if(t.v[k].kind == RP) {
 190 | 							depth--;
 191 | 						}
 192 | 						if(depth < 0) {
 193 | 							break;
 194 | 						}
 195 | 					}
 196 | 					more = depth > 0;
 197 | 				}
 198 | 
 199 | 				if(!sh.jobs.interactive && t.error && strcmp(t.error, "line continuation") &&
 200 | 				   strcmp(t.error, "unfinished here-document")) {
 201 | 					more = 0;
 202 | 				}
 203 | 				tokens_free(&t);
 204 | 				if(!more) {
 205 | 					break;
 206 | 				}
 207 | 				char *extra = NULL;
 208 | 				r = read_line(&sh, &extra, "> ", NULL);
 209 | 				if(r <= 0) {
 210 | 					free(extra);
 211 | 					break;
 212 | 				}
 213 | 				size_t a = strlen(line), b = strlen(extra);
 214 | 				line = resize(line, a + b + 1);
 215 | 				memcpy(line + a, extra, b + 1);
 216 | 				free(extra);
 217 | 			}
 218 | 			if(r == -2) {
 219 | 				free(line);
 220 | 				status = sh.status;
 221 | 				putchar('\n');
 222 | 				continue;
 223 | 			}
 224 | 			if(sh.jobs.interactive && signals_prompt(0)) {
 225 | 				free(line);
 226 | 				status = 1;
 227 | 				break;
 228 | 			}
 229 | 			if(sh.exiting) {
 230 | 				free(line);
 231 | 				break;
 232 | 			}
 233 | 			if(r < 0) {
 234 | 				free(line);
 235 | 				status = syserror("read");
 236 | 				break;
 237 | 			}
 238 | 			if(sh.jobs.interactive && history_add(&history, line) < 0) {
 239 | 				free(line);
 240 | 				status = syserror("history");
 241 | 				break;
 242 | 			}
 243 | 			syntax_error = 0;
 244 | 			status = process(&sh, line, dump, &syntax_error);
 245 | 			sh.status = status;
 246 | 			free(line);
 247 | 			if(syntax_error && !sh.jobs.interactive) {
 248 | 				break;
 249 | 			}
 250 | 		}
 251 | 	}
 252 | 	if(sh.exiting) {
 253 | 		status = sh.exit_code;
 254 | 	}
 255 | 	jobs_destroy(&sh.jobs, 1);
 256 | 	history_free(&history);
 257 | 	return status;
 258 | }
```

## Заголовки и все поля структур

Пары #ifndef/#define/#endif защищают от повторного включения заголовка. #include подключает объявления, а не запускает другой файл. Прототип с точкой с запятой объявляет функцию; тело находится в .c. typedef даёт типу короткое имя. struct может содержать указатель next на такой же тип, поскольку размер указателя известен без бесконечного вложения структур.

### builtins.h

Подключает Shell из exec.h, объявляет проверку имени и выполнение builtin. argc включает имя, argv заканчивается NULL.

```text
   1 | #ifndef BUILTINS_H
   2 | #define BUILTINS_H
   3 | #include "exec.h"
   4 | int builtin_known(const char *name);
   5 | int builtin_run(Shell *sh, char **argv, size_t argc);
   6 | #endif
```

### completion.h

start/end — заменяемый диапазон строки (end не включён); replacement — готовая безопасно цитированная замена; matches/count — найденные имена. completion_free освобождает результат даже при отсутствии замены.

```text
   1 | #ifndef COMPLETION_H
   2 | #define COMPLETION_H
   3 | #include <stddef.h>
   4 | typedef struct {
   5 | 	size_t start, end;
   6 | 	char *replacement;
   7 | 	char **matches;
   8 | 	size_t count;
   9 | } Completion;
  10 | int completion_find(const char *line, size_t cursor, Completion *result);
  11 | void completion_free(Completion *result);
  12 | #endif
```

### editor.h

Коды EDITOR_LINE=1, EOF=0, ERROR=-1, CANCEL=-2, SIGNAL=-3 различают результат чтения. editor_readline возвращает строку через char **, сигнал через int *, callback tick/context позволяют собирать фоновые события при ожидании клавиш.

```text
   1 | #ifndef EDITOR_H
   2 | #define EDITOR_H
   3 | #include "history.h"
   4 | enum { EDITOR_LINE = 1, EDITOR_EOF = 0, EDITOR_ERROR = -1, EDITOR_CANCEL = -2, EDITOR_SIGNAL = -3 };
   5 | int editor_readline(const char *prompt, const History *history, char **line, int *signal_number,
   6 | 					void (*tick)(void *), void *context);
   7 | #endif
```

### exec.h

Shell: jobs — таблица заданий, status — код последней команды, exiting — запрос завершения, exit_code — будущий код выхода, exit_warned — предупреждение об остановленных заданиях уже показано, group — наследуемая группа вложенного исполнения. execute получает Shell по адресу, поэтому меняет состояние вызывающего.

```text
   1 | #ifndef EXEC_H
   2 | #define EXEC_H
   3 | #include "parser.h"
   4 | #include "jobs.h"
   5 | typedef struct {
   6 | 	Jobs jobs;
   7 | 	int status, exiting, exit_code, exit_warned;
   8 | 	pid_t group;
   9 | } Shell;
  10 | int execute(Shell *sh, const Node *n);
  11 | #endif
```

### expand.h

Объявляет раскрытие маски $?, а также специальную обработку текста here-doc. Обе функции возвращают новые строки, которые вызывающий освобождает.

```text
   1 | #ifndef EXPAND_H
   2 | #define EXPAND_H
   3 | char *expand_status(const char *text, const char *mask, int status);
   4 | char *expand_body(const char *text, int status);
   5 | #endif
```

### history.h

HISTORY_LIMIT=500 ограничивает память. items — массив собственных копий строк, count — количество. history_get отдаёт заимствованный указатель, history_free освобождает всё. Файлового сохранения истории здесь нет.

```text
   1 | #ifndef HISTORY_H
   2 | #define HISTORY_H
   3 | #include <stddef.h>
   4 | enum { HISTORY_LIMIT = 500 };
   5 | typedef struct {
   6 | 	char **items;
   7 | 	size_t count;
   8 | } History;
   9 | int history_add(History *history, const char *text);
  10 | const char *history_get(const History *history, size_t index);
  11 | void history_free(History *history);
  12 | #endif
```

### jobs.h

Process хранит pid, закодированный wait-status, done и stopped. Job хранит id (%n), pgid (группа процессов), label, массив procs/count, background, notified, order (активность для + и -), modes/has_modes для остановленного терминала и next. Jobs хранит head, clock, interactive, tty, shell_pgid и обычные modes оболочки. PID, PGID и номер задания — разные величины.

```text
   1 | #ifndef JOBS_H
   2 | #define JOBS_H
   3 | #include <sys/types.h>
   4 | #include <termios.h>
   5 | #include <stddef.h>
   6 | typedef struct {
   7 | 	pid_t pid;
   8 | 	int status, done, stopped;
   9 | } Process;
  10 | typedef struct Job {
  11 | 	int id, background, notified;
  12 | 	unsigned long order;
  13 | 	pid_t pgid;
  14 | 	char *label;
  15 | 	Process *procs;
  16 | 	size_t count;
  17 | 	struct termios modes;
  18 | 	int has_modes;
  19 | 	struct Job *next;
  20 | } Job;
  21 | typedef struct {
  22 | 	Job *head;
  23 | 	unsigned long clock;
  24 | 	int interactive, tty;
  25 | 	pid_t shell_pgid;
  26 | 	struct termios modes;
  27 | } Jobs;
  28 | int jobs_init(Jobs *j, int interactive);
  29 | Job *jobs_add(Jobs *j, const char *label, int background);
  30 | void jobs_process(Job *j, pid_t pid);
  31 | void jobs_poll(Jobs *j);
  32 | int job_state(const Job *j);
  33 | int job_status(const Job *j);
  34 | void jobs_remove(Jobs *j, Job *job);
  35 | void jobs_print(Jobs *j, int notify);
  36 | Job *jobs_find(Jobs *j, const char *spec);
  37 | int jobs_wait(Jobs *j, Job *job, int foreground);
  38 | void jobs_resume(Jobs *j, Job *job);
  39 | int jobs_terminal(Jobs *j, pid_t pgid);
  40 | void jobs_destroy(Jobs *j, int terminate);
  41 | int jobs_stopped(Jobs *j);
  42 | #endif
```

### lexer.h

Kind перечисляет типы токенов. Token: kind — тип, text — снятые кавычки, pos — байтовая позиция, plain — не было цитирования, status — маска активных $?, body — текст here-doc, heredoc — слово-разделитель. Tokens: v — массив, n — количество, error — первая ошибка, incomplete — требуется продолжение. END включён в массив.

```text
   1 | #ifndef LEXER_H
   2 | #define LEXER_H
   3 | #include <stddef.h>
   4 | typedef enum {
   5 | 	WORD,
   6 | 	PIPE,
   7 | 	AMP,
   8 | 	SEMI,
   9 | 	AND,
  10 | 	OR,
  11 | 	LP,
  12 | 	RP,
  13 | 	IN,
  14 | 	OUT,
  15 | 	APP,
  16 | 	END,
  17 | 	IO_NUMBER,
  18 | 	DUP_IN,
  19 | 	DUP_OUT,
  20 | 	HEREDOC,
  21 | 	HERESTRING
  22 | } Kind;
  23 | typedef struct {
  24 | 	Kind kind;
  25 | 	char *text;
  26 | 	size_t pos;
  27 | 	int plain;
  28 | 	char *status;
  29 | 	char *body;
  30 | 	int heredoc;
  31 | } Token;
  32 | typedef struct {
  33 | 	Token *v;
  34 | 	size_t n;
  35 | 	char *error;
  36 | 	int incomplete;
  37 | } Tokens;
  38 | Tokens lex(const char *s);
  39 | void tokens_free(Tokens *t);
  40 | void tokens_dump(const Tokens *t);
  41 | #endif
```

### parser.h

Redirect: kind — операция, path — её операнд (не обязательно путь), fd — цель, explicit_fd — номер был указан явно, status — маска, body — here-doc, expand_body — разрешено раскрытие тела, next — следующее перенаправление. NodeKind задаёт виды AST. Node: left/right — потомки, argv — аргументы с NULL, arg_status — параллельные маски, argc — число аргументов, redir — начало списка. SIMPLE использует argv, SUB/BACKGROUND — left, бинарные виды — обоих потомков.

```text
   1 | #ifndef PARSER_H
   2 | #define PARSER_H
   3 | #include "lexer.h"
   4 | typedef struct Redirect {
   5 | 	Kind kind;
   6 | 	char *path;
   7 | 	int fd, explicit_fd;
   8 | 	char *status;
   9 | 	char *body;
  10 | 	int expand_body;
  11 | 	struct Redirect *next;
  12 | } Redirect;
  13 | typedef enum { SIMPLE, SUB, PIPELINE, BOTH, EITHER, SEQUENCE, BACKGROUND } NodeKind;
  14 | typedef struct Node {
  15 | 	NodeKind kind;
  16 | 	struct Node *left, *right;
  17 | 	char **argv;
  18 | 	char **arg_status;
  19 | 	size_t argc;
  20 | 	Redirect *redir;
  21 | } Node;
  22 | Node *parse(const Tokens *t, char **error);
  23 | void node_free(Node *n);
  24 | void node_dump(const Node *n, int depth);
  25 | char *node_label(const Node *n);
  26 | #endif
```

### redir.h

SavedFd: target — изменяемый номер, saved — резервная копия или -1 для исходно закрытого fd, flags — исходные флаги, next — следующая запись. fd_close/fd_dup2 работают с ОС, остальные функции применяют или откатывают перенаправления builtin.

```text
   1 | #ifndef REDIR_H
   2 | #define REDIR_H
   3 | #include "parser.h"
   4 | typedef struct SavedFd {
   5 | 	int target, saved, flags;
   6 | 	struct SavedFd *next;
   7 | } SavedFd;
   8 | int redirect_apply(const Redirect *r, int status);
   9 | int redirect_save(const Redirect *r, SavedFd **saved);
  10 | int redirect_restore(SavedFd *saved);
  11 | int fd_close(int fd);
  12 | int fd_dup2(int from, int to);
  13 | #endif
```

### signals.h

Объявляет настройку сигналов для оболочки, детей и приглашения, а также чтение/сброс флагов. Сами переменные-флаги скрыты внутри signals.c.

```text
   1 | #ifndef SIGNALS_H
   2 | #define SIGNALS_H
   3 | int signals_setup(int interactive);
   4 | int signals_child(void);
   5 | int signals_prompt(int enabled);
   6 | int signals_interrupt(void);
   7 | int signals_child_changed(void);
   8 | #endif
```

### util.h

Объявляет операции памяти/копирования, печать ошибок и диагностическое цитирование. size_t приходит из stddef.h.

```text
   1 | #ifndef UTIL_H
   2 | #define UTIL_H
   3 | #include <stddef.h>
   4 | void *mem(size_t n);
   5 | void *resize(void *p, size_t n);
   6 | char *copy(const char *s);
   7 | void error(const char *where, const char *message);
   8 | int syserror(const char *where);
   9 | void print_quoted(const char *s);
  10 | #endif
```

## Системные вызовы на примере двух команд

`echo hello | tr a-z A-Z` создаёт два процесса и один канал данных. pipe выдаёт пару номеров: [0] читает, [1] пишет. В первом ребёнке dup2(writer,1) заменяет stdout; во втором dup2(reader,0) заменяет stdin. После dup2 исходные лишние номера закрывают. Родитель тоже закрывает свои копии. Если оставить хоть одну ненужную копию writer открытой, читатель может никогда не увидеть EOF. Обе стадии создаются до ожидания. Дополнительный barrier pipe выпускает их после назначения группы и передачи терминала.

fork создаёт ребёнка с копиями адресного пространства и таблицы fd. Изменение обычной переменной после fork не меняет переменную родителя. При этом унаследованные fd ссылаются на общие открытые объекты ядра. execve заменяет код/данные процесса новой программой, но сохраняет PID и незакрытые fd без CLOEXEC. waitpid собирает событие ребёнка и при завершении освобождает его запись в ядре.

В `ls missing >e 2>&1` сначала stdout указывает на файл, затем stderr копирует этот текущий stdout. В `ls missing 2>&1 >e` stderr сначала копирует терминал; последующее изменение stdout не перенаправляет stderr. dup2 копирует текущую ссылку, не создаёт вечную связь между номерами.

`(cd /tmp; pwd); pwd` запускает группу в ребёнке. chdir меняет его каталог, поэтому каталог основной оболочки остаётся прежним. Для обычного cd отдельного ребёнка нет — иначе команда не смогла бы сменить каталог самой оболочки.

## Сигналы и ваши проверки

- Ctrl+C у выполняющейся команды: терминал посылает INT foreground-группе, дети заканчиваются, jobs_wait возвращает терминал оболочке. У приглашения редактор получает байт и отменяет строку.
- Ctrl+Z у конвейера: TSTP получает группа. Задание Stopped, когда остановлены все оставшиеся живые стадии. Остановка только среднего PID оставляет Running, если другие работают.
- `bg %1`: SIGCONT всей группе, без передачи терминала. `fg %1`: передача терминала, восстановление режимов, CONT и ожидание.
- `kill %1`: TERM всей группе и дополнительный CONT для остановленных. Готовые wait-события собираются; однократный Done является уведомлением, не живым заданием.
- `sleep 3 | sleep 1 &` и `wait %1`: ожидание всех стадий около трёх секунд. Код при нормальном завершении определяется последней стадией.
- `ps -j` — внешняя программа. PGID всех стадий одного конвейера должен совпадать. PID у стадий разные.

Записи `(Ctrl+Z)`, `<pid sleep 222>` и стрелки `->` в примерах — пояснения, не буквальные команды. Ctrl+Z нажимают на клавиатуре. Вместо `<pid sleep 222>` подставляют реальное число из ps -j, например `kill -TSTP 12345`.

## Что делают тесты и Makefile

Весь проект и автоматические тесты написаны на C. Makefile собирает все src/*.c в mysh; заголовки входят в зависимости, поэтому после их изменения нужна пересборка. Проверяет название стандарта C23: GCC 13 использует -std=c2x, более новые компиляторы понимают -std=c23. -Wall/-Wextra/-Wpedantic включают предупреждения. `make` без изменений пишет Nothing to be done — это нормально.

tests/test_common.c содержит require (останавливает тест при провале), sleep_ms/write_all (надёжное ожидание/запись), wait_timeout (контроль зависания), read_stream/read_file (сбор вывода), run_program (fork, подготовка stdin/stdout/stderr, exec, ожидание), result_free и shell_path. close_extra_fds перед exec закрывает лишние **унаследованные от среды тестирования** номера по /proc/self/fd, сохраняя 0/1/2. Это выполняется до запуска mysh и не скрывает дескрипторы, которые откроет сама оболочка. Проверка Valgrind по-прежнему требует отсутствия дополнительных fd на выходе.

tests/test_shell.c проверяет неинтерактивное исполнение: 13 групп, в том числе 62 сравнения результата/кода с Bash, неверный синтаксис, кавычки, перенаправления, here-doc/string, статусы, длинные конвейеры, большие тела, ожидание и fd. Bash используется только как эталон в тестах; сама оболочка не передаёт ему команды для исполнения.

tests/test_pty.c создаёт настоящий псевдотерминал. open_terminal открывает master/slave, fork/setsid дают дочерней оболочке управляющий терминал. expect читает с ограничением времени и ищет ожидаемый фрагмент. command отправляет текст и ждёт подтверждения Enter и нового приглашения. close_terminal завершает оболочку и закрывает master. Сценарии проверяют сигналы, группы, fg/bg, отдельную остановку, редактор, историю, Tab, here-doc и возврат режимов. Байты 3/26 имитируют Ctrl+C/Z через терминал, а не заменяют весь сценарий прямым kill.

tests/validate.c: step запускает шаг, сохраняет stdout/stderr/код в validation-results.txt и требует ожидаемый результат; simple — успешный шаг; build — чистая сборка конкретным компилятором и тесты; valgrind проверяет коды, ошибки, утечки памяти и fd. main последовательно проводит GCC, Clang, статический анализ, ASan/UBSan, повторные PTY-прогоны и Valgrind. PASS пишется только после последнего успешного этапа. Файл validation-results.txt — фактический журнал, а не обещание результата.

При первом прогоне этой редакции Valgrind обнаружил унаследованный /dev/ptmx от среды запуска. Проверка не была ослаблена: запускатель тестов теперь закрывает посторонние fd до exec, и полный прогон выполняется заново. Обычная оболочка сохраняет стандартную возможность наследования пользовательских fd.

## Запуск и ручные примеры

Распакуйте архив в Linux/Ubuntu (WSL), перейдите в mysh-project:

```sh
make
./mysh
```

Разовый запуск из обычного Bash:

```sh
./mysh -c 'echo hello | tr a-z A-Z'
./mysh -c 'nosuchcmd; echo $?'
./mysh --dump-tokens -c 'echo "a b" 2>&1 | cat'
./mysh --dump-ast -c '(echo one; echo two) | cat && echo ok'
```

Внутри mysh вводят саму команду без повторного `./mysh -c`. Одинарные внешние кавычки при запуске из Bash не дают именно Bash заранее раскрыть $?.

```sh
make test
make test-pty
make test-repeat
make check
```

Для полного make check нужны GCC, Clang, make и Valgrind. Исполняемый файл намеренно собирается в Ubuntu из исходников. Если сохранился старый mysh с неверными правами, `make clean` и `make` создадут новый; это также решает ситуацию, когда make считает старую сборку актуальной.

Внутри оболочки попробуйте:

```sh
echo hello | tr a-z A-Z
ls /nonexistent > /tmp/mysh-errors.txt 2>&1; cat /tmp/mysh-errors.txt
cat <<< "строка"
(cd /tmp; pwd); pwd
false || echo "сработало"
nosuchcmd
echo $?
sleep 3 | sleep 1 &
wait %1
cat << end
первая строка
вторая строка
end
```

Для интерактивных проверок запустите `sleep 100`, нажмите Ctrl+Z, затем `jobs`, `bg`, `jobs`, `fg`, Ctrl+C. Введите несколько echo, проверьте стрелки вверх/вниз и возврат черновика. Для Tab начните имя реально существующего файла текущего каталога. Чтобы проверить exit-код: внутри mysh `exit 3`, затем уже в родительском Bash `echo $?`.

## Границы реализации

Это учебное подмножество: нет циклов/if языка Bash, общих переменных $HOME, шаблонов *, подстановок $(...), отдельного builtin exec и файлового сохранения истории. Поддерживается специальная подстановка $?. Неподдерживаемые конструкции без кавычек диагностируются; цитированный текст по правилам проекта может оставаться буквальным. Встроенная cd без аргументов при этом берёт HOME из окружения — это не раскрытие текста `$HOME` пользователем. Успешные тесты подтверждают проверенные сценарии и не означают совместимость со всем Bash.

