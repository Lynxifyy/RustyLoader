//! Where a signaling connection goes, and which part of the URL must never be logged.
//!
//! The launcher hands the native transport a signaling URL. For the Microsoft/PlayFab path that URL
//! carries the Minecraft services token as a query parameter (the shape the launcher's own
//! `ConnectionManagerTest` pins: `wss://…/ws?token=…`). The token is the credential the signaling
//! service authenticates the WebSocket with, so it has to leave the URL and become an
//! `Authorization` header; it must also never reach a log line, an error string or a panic message.
//!
//! This module is pure so both rules are tested without a socket:
//!
//! * [`SignalingEndpoint::dial_url`] is the URL actually dialled, with the credential removed.
//! * [`SignalingEndpoint::display_url`] is the same URL with every other sensitive query value
//!   redacted, safe to log.
//! * [`SignalingEndpoint::token`] is the credential, if the URL carried one.
//!
//! A URL this parser cannot use is a typed [`EndpointError`], never a guess. The transport reports it
//! as a non-retryable failure, because retrying the same malformed URL cannot succeed.

use std::fmt;

/// The schemes the WebSocket transport can dial. `https`/`http` are the HTTP-signaling scheme and
/// are deliberately not accepted here: this transport speaks the WebSocket signaling protocol, and
/// quietly rewriting `https` to `wss` would hide a caller that is using the wrong endpoint.
const SUPPORTED_SCHEMES: [&str; 2] = ["ws", "wss"];

/// A parsed signaling URL.
///
/// `Debug` is written by hand so a stray `{:?}` in a log cannot print the token.
#[derive(Clone, PartialEq, Eq)]
pub struct SignalingEndpoint {
    dial_url: String,
    display_url: String,
    token: Option<String>,
    session_id: Option<String>,
    request_id: Option<String>,
}

impl SignalingEndpoint {
    /// The URL to dial. The credential has been removed; it travels in the `Authorization` header.
    pub fn dial_url(&self) -> &str {
        &self.dial_url
    }

    /// The URL to put in a log line. Every sensitive query value is redacted.
    pub fn display_url(&self) -> &str {
        &self.display_url
    }

    /// The credential the URL carried, if any.
    pub fn token(&self) -> Option<&str> {
        self.token.as_deref()
    }

    /// A `session-id` the URL asked for. The transport otherwise uses the caller's network id.
    pub fn session_id(&self) -> Option<&str> {
        self.session_id.as_deref()
    }

    /// A `request-id` the URL asked for. The transport otherwise generates one per attempt.
    pub fn request_id(&self) -> Option<&str> {
        self.request_id.as_deref()
    }

    /// Replaces the credential in `text`, for error strings a library may have built from the URL.
    ///
    /// Short values are left alone: a one- or two-character "token" would match ordinary words and
    /// redact the diagnostic into uselessness, and no real credential is that short.
    pub fn redact(&self, text: &str) -> String {
        match self.token.as_deref() {
            Some(token) if token.len() >= MIN_REDACTABLE_TOKEN_LEN => {
                let encoded = percent_encode(token);
                text.replace(token, REDACTED).replace(&encoded, REDACTED)
            }
            _ => text.to_string(),
        }
    }
}

impl fmt::Debug for SignalingEndpoint {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("SignalingEndpoint")
            .field("dial_url", &self.display_url)
            .field("token", &self.token.as_ref().map(|_| REDACTED))
            .field("session_id", &self.session_id)
            .field("request_id", &self.request_id)
            .finish()
    }
}

/// Why a URL could not be turned into an endpoint.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum EndpointError {
    /// The string is empty.
    Empty,
    /// There is no `scheme://` prefix.
    MissingScheme,
    /// The scheme is not one this transport speaks.
    UnsupportedScheme(String),
    /// There is a scheme but no host.
    MissingHost,
}

impl fmt::Display for EndpointError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Empty => write!(f, "the signaling url is empty"),
            Self::MissingScheme => write!(f, "the signaling url has no scheme"),
            Self::UnsupportedScheme(scheme) => write!(
                f,
                "the signaling url uses {scheme}, but this transport speaks ws or wss"
            ),
            Self::MissingHost => write!(f, "the signaling url has no host"),
        }
    }
}

impl std::error::Error for EndpointError {}

/// Parses a signaling URL.
///
/// The credential is accepted in the query (`token`, `access_token`, `mc_token`, `authorization`) or
/// as the URL userinfo (`wss://<token>@host/…`). The first one found wins; every credential-shaped
/// parameter is removed from the dial URL either way, so it cannot be echoed by a library error.
pub fn parse_endpoint(raw: &str) -> Result<SignalingEndpoint, EndpointError> {
    let raw = raw.trim();
    if raw.is_empty() {
        return Err(EndpointError::Empty);
    }
    let (scheme, rest) = raw.split_once("://").ok_or(EndpointError::MissingScheme)?;
    let scheme = scheme.to_ascii_lowercase();
    if !SUPPORTED_SCHEMES.contains(&scheme.as_str()) {
        return Err(EndpointError::UnsupportedScheme(scheme));
    }

    let rest = rest.split('#').next().unwrap_or(rest);
    let (authority_and_path, query) = match rest.split_once('?') {
        Some((head, query)) => (head, Some(query)),
        None => (rest, None),
    };

    // Userinfo is the second place a credential is sometimes put. Strip it from the dial URL in
    // every case, even when a query token wins, so it cannot leak through the authority.
    let (userinfo, host_and_path) = match authority_and_path.split_once('@') {
        Some((userinfo, host)) => (Some(userinfo), host),
        None => (None, authority_and_path),
    };
    if host_and_path.is_empty() {
        return Err(EndpointError::MissingHost);
    }

    let mut token = None;
    let mut session_id = None;
    let mut request_id = None;
    let mut kept: Vec<(&str, &str)> = Vec::new();
    let mut redacted: Vec<(String, String)> = Vec::new();

    if let Some(query) = query {
        for pair in query.split('&') {
            if pair.is_empty() {
                continue;
            }
            let (raw_key, raw_value) = pair.split_once('=').unwrap_or((pair, ""));
            let key = percent_decode(raw_key);
            let lower = key.to_ascii_lowercase();
            if is_token_key(&lower) {
                if token.is_none() {
                    let value = percent_decode(raw_value);
                    if !value.is_empty() {
                        token = Some(value);
                    }
                }
                continue;
            }
            if lower == "session-id" || lower == "session_id" {
                if session_id.is_none() {
                    session_id = non_empty(percent_decode(raw_value));
                }
                continue;
            }
            if lower == "request-id" || lower == "request_id" {
                if request_id.is_none() {
                    request_id = non_empty(percent_decode(raw_value));
                }
                continue;
            }
            kept.push((raw_key, raw_value));
            let value = if is_sensitive_key(&lower) {
                REDACTED.to_string()
            } else {
                raw_value.to_string()
            };
            redacted.push((raw_key.to_string(), value));
        }
    }

    // Userinfo is the second place a credential is sometimes put, and only a fallback: a query
    // token is the launcher's explicit form and wins. Either way the authority is stripped.
    if token.is_none() {
        token = userinfo.and_then(token_from_userinfo);
    }

    let dial_url = rebuild(&scheme, host_and_path, &kept);
    let display_url = rebuild_owned(&scheme, host_and_path, &redacted);

    Ok(SignalingEndpoint {
        dial_url,
        display_url,
        token,
        session_id,
        request_id,
    })
}

/// The prefix a redacted value gets.
const REDACTED: &str = "REDACTED";

/// Tokens shorter than this are not redacted out of free text: they would match ordinary words.
const MIN_REDACTABLE_TOKEN_LEN: usize = 8;

fn non_empty(value: String) -> Option<String> {
    if value.is_empty() {
        None
    } else {
        Some(value)
    }
}

fn token_from_userinfo(userinfo: &str) -> Option<String> {
    // `user:password` is the generic shape; for a signaling URL the useful half is the password.
    let value = userinfo
        .rsplit_once(':')
        .map(|(_, pass)| pass)
        .unwrap_or(userinfo);
    non_empty(percent_decode(value))
}

fn is_token_key(lower: &str) -> bool {
    matches!(
        lower,
        "token"
            | "access_token"
            | "accesstoken"
            | "mc_token"
            | "mctoken"
            | "authorization"
            | "auth_token"
    )
}

fn is_sensitive_key(lower: &str) -> bool {
    [
        "token",
        "key",
        "secret",
        "sig",
        "signature",
        "ticket",
        "auth",
        "session",
        "password",
        "passwd",
        "credential",
    ]
    .iter()
    .any(|needle| lower.contains(needle))
}

fn rebuild(scheme: &str, host_and_path: &str, pairs: &[(&str, &str)]) -> String {
    let mut url = format!("{scheme}://{host_and_path}");
    if !pairs.is_empty() {
        url.push('?');
        url.push_str(
            &pairs
                .iter()
                .map(|(k, v)| format!("{k}={v}"))
                .collect::<Vec<_>>()
                .join("&"),
        );
    }
    url
}

fn rebuild_owned(scheme: &str, host_and_path: &str, pairs: &[(String, String)]) -> String {
    let mut url = format!("{scheme}://{host_and_path}");
    if !pairs.is_empty() {
        url.push('?');
        url.push_str(
            &pairs
                .iter()
                .map(|(k, v)| format!("{k}={v}"))
                .collect::<Vec<_>>()
                .join("&"),
        );
    }
    url
}

/// Decodes `%XX` escapes. A malformed escape is left as written rather than dropped, so a token
/// containing a stray `%` is not silently changed.
fn percent_decode(value: &str) -> String {
    let bytes = value.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i] == b'%' && i + 2 < bytes.len() {
            if let (Some(high), Some(low)) = (hex_value(bytes[i + 1]), hex_value(bytes[i + 2])) {
                out.push((high << 4) | low);
                i += 3;
                continue;
            }
        }
        out.push(bytes[i]);
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// Encodes the characters a URL would escape, for the redaction of an error string that contains
/// the credential in encoded form.
fn percent_encode(value: &str) -> String {
    let mut out = String::with_capacity(value.len());
    for byte in value.bytes() {
        match byte {
            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'-' | b'_' | b'.' | b'~' => {
                out.push(byte as char)
            }
            _ => out.push_str(&format!("%{byte:02X}")),
        }
    }
    out
}

fn hex_value(byte: u8) -> Option<u8> {
    match byte {
        b'0'..=b'9' => Some(byte - b'0'),
        b'a'..=b'f' => Some(byte - b'a' + 10),
        b'A'..=b'F' => Some(byte - b'A' + 10),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const TOKEN: &str = "eyJhbGciOiJSUzI1NiIsInR5cCI6IkpXVCJ9.payload.signature";

    #[test]
    fn a_query_token_moves_out_of_the_url_and_into_the_token_field() {
        let endpoint =
            parse_endpoint(&format!("wss://signal.example/ws?token={TOKEN}&x=1")).unwrap();
        assert_eq!(endpoint.token(), Some(TOKEN));
        assert_eq!(endpoint.dial_url(), "wss://signal.example/ws?x=1");
        assert!(!endpoint.display_url().contains(TOKEN));
        assert!(!endpoint.dial_url().contains(TOKEN));
    }

    #[test]
    fn the_token_parameter_names_the_launcher_uses_are_all_understood() {
        for key in [
            "token",
            "access_token",
            "mc_token",
            "mcToken",
            "Authorization",
        ] {
            let endpoint =
                parse_endpoint(&format!("wss://signal.example/ws?{key}={TOKEN}")).unwrap();
            assert_eq!(endpoint.token(), Some(TOKEN), "key {key}");
            assert_eq!(endpoint.dial_url(), "wss://signal.example/ws", "key {key}");
        }
    }

    #[test]
    fn a_userinfo_token_is_understood_and_removed() {
        let endpoint = parse_endpoint(&format!("wss://{TOKEN}@signal.example/ws")).unwrap();
        assert_eq!(endpoint.token(), Some(TOKEN));
        assert_eq!(endpoint.dial_url(), "wss://signal.example/ws");
        assert!(!endpoint.display_url().contains(TOKEN));
    }

    #[test]
    fn a_user_password_userinfo_uses_the_password_as_the_token() {
        let endpoint = parse_endpoint(&format!("wss://ignored:{TOKEN}@signal.example/ws")).unwrap();
        assert_eq!(endpoint.token(), Some(TOKEN));
        assert_eq!(endpoint.dial_url(), "wss://signal.example/ws");
    }

    #[test]
    fn a_query_token_wins_over_userinfo() {
        let endpoint = parse_endpoint(&format!(
            "wss://other:{TOKEN}@signal.example/ws?token=query-token"
        ))
        .unwrap();
        assert_eq!(endpoint.token(), Some("query-token"));
    }

    #[test]
    fn a_percent_encoded_token_is_decoded() {
        let endpoint = parse_endpoint("wss://signal.example/ws?token=a%2Bb%2Fc%3D").unwrap();
        assert_eq!(endpoint.token(), Some("a+b/c="));
    }

    #[test]
    fn other_sensitive_values_are_redacted_in_the_display_url_but_kept_for_the_dial() {
        let endpoint = parse_endpoint("wss://signal.example/ws?api_key=secret&region=eu").unwrap();
        assert_eq!(
            endpoint.dial_url(),
            "wss://signal.example/ws?api_key=secret&region=eu"
        );
        assert_eq!(
            endpoint.display_url(),
            "wss://signal.example/ws?api_key=REDACTED&region=eu"
        );
    }

    #[test]
    fn the_real_signal_path_and_network_id_are_preserved() {
        let endpoint = parse_endpoint(&format!(
            "wss://signal.franchise.minecraft-services.net/ws/v1.0/signaling/1234567890?token={TOKEN}"
        ))
        .unwrap();
        assert_eq!(
            endpoint.dial_url(),
            "wss://signal.franchise.minecraft-services.net/ws/v1.0/signaling/1234567890"
        );
        assert_eq!(endpoint.token(), Some(TOKEN));
        assert!(!endpoint.display_url().contains(TOKEN));
    }

    #[test]
    fn a_url_without_a_token_still_parses() {
        let endpoint = parse_endpoint("wss://signal.example/ws").unwrap();
        assert_eq!(endpoint.token(), None);
        assert_eq!(endpoint.dial_url(), "wss://signal.example/ws");
        assert_eq!(endpoint.display_url(), "wss://signal.example/ws");
    }

    #[test]
    fn session_and_request_ids_are_lifted_out_of_the_query() {
        let endpoint =
            parse_endpoint("wss://signal.example/ws?session-id=s-9&request-id=r-4&region=eu")
                .unwrap();
        assert_eq!(endpoint.session_id(), Some("s-9"));
        assert_eq!(endpoint.request_id(), Some("r-4"));
        assert_eq!(endpoint.dial_url(), "wss://signal.example/ws?region=eu");
    }

    #[test]
    fn a_fragment_is_dropped() {
        let endpoint = parse_endpoint("wss://signal.example/ws?token=abc#fragment").unwrap();
        assert_eq!(endpoint.dial_url(), "wss://signal.example/ws");
    }

    #[test]
    fn an_empty_token_value_is_not_a_token() {
        let endpoint = parse_endpoint("wss://signal.example/ws?token=").unwrap();
        assert_eq!(endpoint.token(), None);
        assert_eq!(endpoint.dial_url(), "wss://signal.example/ws");
    }

    #[test]
    fn every_credential_shaped_parameter_is_removed_even_when_a_later_one_wins() {
        let endpoint =
            parse_endpoint("wss://signal.example/ws?token=first&access_token=second&keep=1")
                .unwrap();
        assert_eq!(endpoint.token(), Some("first"));
        assert_eq!(endpoint.dial_url(), "wss://signal.example/ws?keep=1");
    }

    #[test]
    fn an_https_url_is_refused_rather_than_rewritten() {
        assert_eq!(
            parse_endpoint("https://signal.example/ws").unwrap_err(),
            EndpointError::UnsupportedScheme("https".into())
        );
    }

    #[test]
    fn a_string_without_a_scheme_is_refused() {
        assert_eq!(
            parse_endpoint("signal.example/ws").unwrap_err(),
            EndpointError::MissingScheme
        );
    }

    #[test]
    fn an_empty_url_is_refused() {
        assert_eq!(parse_endpoint("   ").unwrap_err(), EndpointError::Empty);
    }

    #[test]
    fn a_url_with_no_host_is_refused() {
        assert_eq!(
            parse_endpoint("wss://?token=x").unwrap_err(),
            EndpointError::MissingHost
        );
    }

    #[test]
    fn redact_removes_the_token_from_a_library_error_string() {
        let endpoint = parse_endpoint(&format!("wss://signal.example/ws?token={TOKEN}")).unwrap();
        let text = format!("could not connect to wss://signal.example/ws?token={TOKEN}");
        let redacted = endpoint.redact(&text);
        assert!(!redacted.contains(TOKEN));
        assert!(redacted.contains(REDACTED));
    }

    #[test]
    fn redact_removes_the_percent_encoded_form_too() {
        let token = "a+b/c=0123456789";
        let endpoint =
            parse_endpoint("wss://signal.example/ws?token=a%2Bb%2Fc%3D0123456789").unwrap();
        assert_eq!(endpoint.token(), Some(token));
        let text = format!(
            "url was wss://signal.example/ws?token={}",
            percent_encode(token)
        );
        let redacted = endpoint.redact(&text);
        assert!(!redacted.contains(&percent_encode(token)));
        assert!(redacted.contains(REDACTED));
    }

    #[test]
    fn a_very_short_token_is_not_redacted_out_of_ordinary_words() {
        let endpoint = parse_endpoint("wss://signal.example/ws?token=ab").unwrap();
        assert_eq!(endpoint.redact("abc ab"), "abc ab");
    }

    #[test]
    fn debug_never_prints_the_token() {
        let endpoint = parse_endpoint(&format!("wss://signal.example/ws?token={TOKEN}")).unwrap();
        let debug = format!("{endpoint:?}");
        assert!(!debug.contains(TOKEN), "{debug}");
        assert!(debug.contains(REDACTED), "{debug}");
    }

    #[test]
    fn a_malformed_percent_escape_is_left_alone() {
        let endpoint = parse_endpoint("wss://signal.example/ws?token=abc%zz").unwrap();
        assert_eq!(endpoint.token(), Some("abc%zz"));
    }
}
