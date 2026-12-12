#!/bin/bash
# Verify a finished PDF: page count, text extraction, and page renders for visual inspection.
# usage: check_pdf.sh <pdf> <outdir>
set -e
pdf="$1"; out="$2"; mkdir -p "$out"
pages=$(python3 -c "import pypdf,sys; print(len(pypdf.PdfReader(sys.argv[1]).pages))" "$pdf")
chars=$(pdftotext "$pdf" - | wc -c)
echo "pages=$pages extracted_chars=$chars"
pdftoppm -r 60 -png "$pdf" "$out/p" >/dev/null
# contact sheet of all pages for a quick look
montage "$out"/p-*.png -tile 6x -geometry +4+4 -background '#888' "$out/contact.png" 2>/dev/null || true
ls "$out" | wc -l
