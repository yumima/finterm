# Statsmodels service

`statsmodels_service.py` backs AI Quant Lab › Statsmodels: a self-contained
econometrics service on statsmodels.

```bash
python statsmodels_service.py <operation> '<json params>'   # prints one JSON object
```

Operations: `check_status`, `ols`, `arima`, `stationarity_tests`, `acf_pacf`,
`granger_causality`, `descriptive`, `cointegration`, `rolling_ols`,
`regime_switching`, `pca`, `decompose`.

Every response is `{success, operation, data | error, error_kind}`; a value that
cannot be computed is null, never 0.0. The parameters of each operation are in
the module docstring and its `op_*` function.
