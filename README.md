# Umineko-rebuild

At first, this project was conceived simply as an engine that directly executed commands like `aspt`, `csp_slot`, and so on, meaning custom commands from Umineko scripts. Because of that, some temporary workarounds (`flush`/`flush2`) may still remain in the source files, though all of this will be cleaned up over time.

This project is not just a copy of Umineko Project or anything similar, it is a rethinking of the architecture behind NScripter style engines. It features a custom preprocessor and a compact scripting engine.

## Preprocessor

The preprocessor was inspired by the C/C++ preprocessor, with the addition of special `#change` and `#locale` directives for processing Umineko script files so the game itself launches faster. The preprocessor also supports basic `#define`, `#ifdef`, `#ifndef`, `#elif`, `#else`, `#endif`, and `#undef`, though `#ifdef`, `#elif`, and `#undef` are quite limited and do not let you write extra conditions like in C/C++. So at most you can use `#ifdef MACRO`.

### `#change`
Essentially this is an analog of `#define`, except the name can start with quotes:
```text
#change "text1" "text2"
```
Afterwards, everywhere in the script where `"text1"` was written gets replaced with `"text2"`. This improves script execution efficiency and avoids heavy aliases like in NScripter. Here is a simple example where we can easily swap a background containing localized text:
```text
#change "years_1980" USED_LOCALE "years_1980"
```
As you can see from the example, `#change` supports string concatenation and we can use other macros to combine them.

### `#locale`
This is the most powerful directive in this preprocessor. As you can see in `scripts/run/umi1-0.umi`, it is written like this:
```text
#locale (...) (...)
```
The first parentheses hold the path to the translation file, and the second hold the script itself. String concatenation is supported inside the parentheses. After processing, `#locale` inserts the script file with the text already translated. Note that all translations and scripts were taken from the [umineko-scripting](https://github.com) repository. Also, `#locale` is not a perfect function, so text shifts can still happen.

Thanks to the preprocessor, we reduce memory consumption, and the program starts up in fractions of a second.

## Engine

In the `scripts/include` and `scripts/run` directories, you can find files with the `.umi` extension. They define many functions like `aspt`, `rain_params`, `csp`, and others that frequently appear in Umineko scripts from the repository mentioned above. From here on, I will call this engine the Umineko language. The Umineko language combines a mix of NScripter, C, BASIC, and a few of my own ideas. Basic graphics commands (`lsp`, `lsph`, ...), arithmetic (`add`, `sub`, ...), and the label system were taken from NScripter. As you might have guessed, the preprocessor comes from C, while the simple `if` and `for` syntax (with minor tweaks) comes from BASIC. For compatibility with the original scripts, I decided to add a `&func` function system, though unlike NScripter, the Umineko language will not execute the code inside them unless they are called. They look similar to NScripter subroutines, except we write `&` instead of `*` when declaring them so they do not get confused with labels. A custom `arr` array system was also implemented. I will explain the syntax below.

### Functions `&func`
```text
&func 
	get %itter
	mov %1, 1  
	mov $str, "text"

	for %1 to %itter do 
		cprint "idx: ", %1, " | ", $str 
	end 
return 

call func 3 ; or func 3 
```

This code will output to the console:
```text
idx: 1 | text 
idx: 2 | text
idx: 3 | text 
```

The `get` command is a direct analog of `getparam` from NScripter. You can specify the argument type (`%` for numbers, `$` for strings).
`mov` works just like everywhere else, moving the value of the right argument into the left one.
The `for` loop is straightforward too: in this function call it will run 3 times, incrementing the variable up to 3 at the end (important note: for now, the `for` loop does not auto increment the given variable on initialization, but assigns it the final value at the end).
Regarding function calls: to distinguish Umineko language scripts from NScripter, functions are called directly via `call`, though you can also just write their name `func` and they will be called as well (which lets us run Umineko scripts without issues).

### Conditions `if`
Here is an example:
```text
mov %true,  1
mov %false, 0

mov %1, 1
mov %2, 0

if %1 == %true and %2 == %false then 
	cprint "TRUE"
else 
	cprint "FALSE"
end 
```

For now, `if` can support two conditions joined by `and` or `or`, or just a single one. There is no `else if` / `elif` implementation yet! Still, there is not much more to explain here, it is pretty obvious.
As a note, nested conditions, loops, and function calls are all supported.

### Arrays `arr`
Arrays are declared here in a rather interesting way. Let us look at an example:
```text
arr array, %, 10 
```

The first argument is the name (`arr` is the keyword for initializing arrays!). In the second we specify the type via `%` or `$`, and the third is the size.
After that, we can access this array:
```text
mov %x, 0
mov array[%x], 10
cprint array[%x]
mov %y, array[%x]
cprint %y
```

The console output will be:
```text
10
10
```

Here we access an element and put the value ten into it, then print it, and then copy the value from the array cell into another variable and print it.

We can also easily combine arrays with loops:
```text
arr vals, %, 20
mov %i, 0
mov %idx, 0

for %i to 19 do 
	mov vals[%idx], 100
	inc %idx 
end 
```

## Now About Optimization

The engine consumes an average of 100 MB of RAM and VRAM during normal gameplay, and when holding `Ctrl` both reach up to 200 MB. GPU and CPU load are minimal, and on a static screen the load is practically zero since we lower the frame rate when nothing is moving. Keeping RAM and VRAM around 100 MB is achieved thanks to an efficient cleaner that strictly enforces the budget and periodically unloads the least recently used textures. The only downside is minor microstutters when holding `Ctrl`, and disk reads can reach up to 1 MB/s, though during normal play the hardware barely breaks a sweat. Below is a screenshot as proof.

![Screen]([assets/images/Screenshot 2026-12-21 182135.png](https://github.com/dev4254/umineko-rebuild/blob/main/assets/images/Screenshot%202026-12-21%20182315.png))

Note: 20 FPS here is because the scene is static, while advancing text runs at 60 FPS.

I also want to mention that even with such low memory usage, the engine supports video/animation playback (thanks to the built in `animationplay` function), lip sync, rain (admittedly a bit buggy, though implemented purely through Umineko language scripts), smooth character movement when needed, and transition effects. Of course, plenty of things are still unimplemented or rough around the edges, but they will be fixed soon.

If anyone actually read this far, I should say that you cannot download a release build yet. Right now only the source code is hosted here, though in the future I may finish the project and add support for different devices. I will also admit that I wrote some chunks of code using AI, but come on guys, everyone does that nowadays. I am responsible for the project architecture, coming up with ways to solve problems, testing, and writing code. I am building this project because I got interested in implementing my own language and got a bit carried away with how visual novels work under the hood.
