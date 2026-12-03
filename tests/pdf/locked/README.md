# Protected PDFs for pdfgate's tests

One page of `tests/pdf/small-pdf.py`, encrypted by pypdf 6.17 with the
user password `q7-zebra` and the owner password `owner-x`, one file for
each of the standard security handler's kinds: RC4 40-bit (R2), RC4
128-bit (R3), AES-128 (R4) and AES-256 (R6). Each has /P written
unsigned (4294967292), as pypdf writes it: EPDF 2.52's aerapdf read
that as -1 and couldn't open R2-R4 with the right password (fixed in
EPDF 2.53). Made here, from scratch: nobody's document.

    from pypdf import PdfWriter
    w = PdfWriter(clone_from="plain.pdf")
    w.encrypt(user_password="q7-zebra", owner_password="owner-x", algorithm="RC4-128")
    w.write("locked-rc4-128.pdf")
