# Historical Most ABI comparison

`verify_most.py` compares the exact historical reference and MU0867 NAV executable identified by their SHA-256 values in the script. It checks executable ELF mapping and seven uniquely matching normalized ARM instruction windows at the recorded addresses. The report contains addresses/hashes, not raw code bytes.

```sh
python3 -B research/std2nav/bindings/verify_most.py \
  --reference-most /path/to/exact/historical/reference/Most \
  --nav-most /path/to/exact/MU0867/NAV/Most \
  --report /path/to/new/local/report.json
```

Both inputs remain local licensed material. The historical comparison reference is a specific retained research input; it is not the current release's default OEM Most input. The checker refuses other hashes and an existing report path. Passing these seven windows does not prove complete ABI equivalence or authorize a runtime hook. A new firmware needs its own reviewed recipe, not weakened hash checks.

A fresh publication-preparation run against the exact retained inputs reproduced all seven unique matches. No executable files are included in this branch.
