// Intl (ICU): number, date and plural formatting, collation, segmentation,
// case mapping and normalization; needs icudtl.dat beside d8.
function check(what, ok, got) {
  if (!ok) { print("FAIL " + what + (got === undefined ? "" : ": " + got)); quit(1); }
  print("ok " + what);
}
let s = new Intl.NumberFormat("en-US").format(1234567.891);
check("number en-US", s === "1,234,567.891", s);
s = new Intl.NumberFormat("de-DE", { style: "currency", currency: "EUR" }).format(1234.5);
check("currency de-DE", s === "1.234,50 €", s);
s = new Intl.DateTimeFormat("en-GB", { dateStyle: "full", timeZone: "UTC" }).format(new Date(Date.UTC(2026, 11, 4)));
check("date en-GB", s === "Friday 4 December 2026", s);
s = new Intl.DateTimeFormat("ja-JP", { dateStyle: "long", timeZone: "UTC" }).format(new Date(Date.UTC(2026, 11, 4)));
check("date ja-JP", s === "2026年12月4日", s);
s = new Intl.DateTimeFormat("en-US", { timeStyle: "short", timeZone: "America/New_York" }).format(new Date(Date.UTC(2026, 11, 4, 17, 30)));
check("time zone", s.replace(/ /g, " ") === "12:30 PM", s);
s = ["z", "ä", "a"].sort(new Intl.Collator("de").compare).join("");
check("collation de", s === "aäz", s);
s = ["z", "ä", "a"].sort(new Intl.Collator("sv").compare).join("");
check("collation sv", s === "azä", s);
check("plural", new Intl.PluralRules("en-US", { type: "ordinal" }).select(22) === "two");
s = new Intl.RelativeTimeFormat("en", { numeric: "auto" }).format(-1, "day");
check("relative time", s === "yesterday", s);
s = new Intl.ListFormat("en", { type: "conjunction" }).format(["a", "b", "c"]);
check("list", s === "a, b, and c", s);
s = [...new Intl.Segmenter("en", { granularity: "word" }).segment("Hello, InstantOS!")].filter((x) => x.isWordLike).length;
check("segmenter", s === 2, s);
check("case mapping", "İstanbul".toLocaleLowerCase("tr") === "istanbul" && "i".toLocaleUpperCase("tr") === "İ");
check("normalize", "é".normalize("NFC") === "é");
check("locales", Intl.DateTimeFormat.supportedLocalesOf(["fr", "ar", "hi", "zh-Hant"]).length === 4);
print("INTL_OK");
