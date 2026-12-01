use crate::fat::Result;

pub struct Token<'a> {
    pub text: &'a str,
    pub quoted: bool,
}

pub fn tokenize(mut input: &str) -> Result<Vec<Token<'_>>> {
    let mut tokens = Vec::new();
    loop {
        input = input.trim_start_matches(|ch: char| ch.is_ascii_whitespace());
        if input.is_empty() {
            return Ok(tokens);
        }
        if let Some(rest) = input.strip_prefix('"') {
            let end = rest.find('"').ok_or("missing closing quote")?;
            tokens.push(Token {
                text: &rest[..end],
                quoted: true,
            });
            input = &rest[end + 1..];
            if input
                .bytes()
                .next()
                .map_or(false, |byte| !byte.is_ascii_whitespace())
            {
                return Err("expected whitespace after quoted string".into());
            }
        } else {
            let end = input
                .find(|ch: char| ch.is_ascii_whitespace())
                .unwrap_or(input.len());
            let text = &input[..end];
            if text.contains('"') {
                return Err("unexpected quote".into());
            }
            tokens.push(Token {
                text,
                quoted: false,
            });
            input = &input[end..];
        }
    }
}
