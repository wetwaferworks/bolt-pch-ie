# Mask timing-only fields in pchie_ternary_measure output. Keep error tables,
# density text, "Bits match reference", and any " (BITS DIFFER)" marker.
BEGIN { sec = "" }
/^Converter cost per weight/ {
    sub(/absmean [0-9]+\.[0-9]+ ns, least squares [0-9]+\.[0-9]+ ns, Lloyd [0-9]+\.[0-9]+ ns/,
        "absmean NS ns, least squares NS ns, Lloyd NS ns")
    print
    next
}
/^\(section run time / { print "(section run time T s)"; next }
/^Scalar speed, one thread/ {
    print "Scalar speed, one thread, n = 4,096: RMSNorm T ns per element; softmax (table 256) T ns; softmax (table 64 + lerp) T ns; softmax (poly 3) T ns per element."
    next
}
/^### M3.2/ { sec = "m32"; print; next }
/^### M3.3/ { sec = "m33"; print; next }
/^### M3.4/ { sec = "m34"; print; next }
/^### / { sec = ""; print; next }
/^## / { sec = ""; print; next }
sec != "" && /^\| / && ($0 ~ /---/ || $0 ~ /Format \| Path/ || $0 ~ /Shape \| Kernel/ || $0 ~ /All-zero blocks/) { print; next }
sec == "m32" && /^\| / {
    if ($0 ~ /\| n\/a \| n\/a \|$/) { print; next }
    sub(/\| [0-9]+\.[0-9]+ \| [0-9]+\.[0-9]+ \|$/, "| T | T |")
    print
    next
}
sec == "m33" && /activation prep:/ {
    sub(/\| [0-9]+\.[0-9]+ \/ [0-9]+\.[0-9]+ \/ [0-9]+\.[0-9]+ \|/, "| T / T / T |")
    print
    next
}
sec == "m33" && /^\| / {
    n = split($0, a, "|")
    printf("|%s|%s|%s| T | T | T |%s|\n", a[2], a[3], a[4], a[8])
    next
}
sec == "m34" && /^\| / {
    if ($0 ~ /n\/a/) { print; next }
    flag = ($0 ~ /BITS DIFFER/) ? " (BITS DIFFER)" : ""
    n = split($0, a, "|")
    printf("|%s| T | T | T%s |\n", a[2], flag)
    next
}
{ print }
