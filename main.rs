mod directory;
mod fat;
mod lexer;
mod shell;

use std::env;
use std::io::{self, BufRead, Write};
use std::path::Path;
use std::process::ExitCode;

use fat::{Fat, Result};
use shell::Shell;

fn run() -> Result<()> {
    let args: Vec<_> = env::args_os().collect();
    if args.len() != 2 {
        return Err("usage: filesys FAT32_IMAGE".into());
    }
    let path = Path::new(&args[1]);
    let image_name = path.file_name().unwrap_or(&args[1]).to_string_lossy();
    let fat = Fat::open(path).map_err(|error| format!("{}: {error}", path.display()))?;
    let mut shell = Shell::new(fat);
    let mut stdin = io::stdin().lock();
    let mut stdout = io::stdout().lock();
    let mut line = String::new();
    loop {
        let slash = if shell.path == "/" { "" } else { "/" };
        write!(stdout, "{image_name}{}{slash}> ", shell.path)
            .and_then(|()| stdout.flush())
            .map_err(|error| error.to_string())?;
        line.clear();
        if stdin
            .read_line(&mut line)
            .map_err(|error| error.to_string())?
            == 0
        {
            break;
        }
        match lexer::tokenize(&line).and_then(|tokens| shell.run(&tokens, &mut stdout)) {
            Ok(true) => (),
            Ok(false) => break,
            Err(error) => eprintln!("Error: {error}"),
        }
    }
    Ok(())
}

fn main() -> ExitCode {
    if let Err(error) = run() {
        eprintln!("Error: {error}");
        ExitCode::FAILURE
    } else {
        ExitCode::SUCCESS
    }
}
