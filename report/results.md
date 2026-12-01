# Doorbell face recognition - evaluation results

## Test data

| Condition | Enrolled people tested | Enrolled-person attempts | Stranger attempts | Total attempts |
|---|---|---|---|---|
| normal | 0 | 0 | 0 | 0 |

People tested: none.
Skipped 6 attempts made with Expect = "Not set".

## Recognition metrics

| Metric | normal |
|---|---|
| Accuracy (all attempts) | n/a |
| Accuracy 95% confidence interval | n/a |
| Recognition rate (enrolled person named correctly) | n/a |
| False reject rate (enrolled shown as Unknown) | n/a |
| Wrong-person rate | n/a |
| False accept rate (stranger given a name) | n/a |
| Correct reject rate (stranger shown as Unknown) | n/a |
| Timeout rate (no result in 10 s) | n/a |
| Mean latency | n/a |
| Median latency | n/a |
| 95th percentile latency | n/a |

Latency runs from the recognize command to the result and leaves out timeouts.

## Outcome counts

| Condition | Correct accept | Correct reject | False reject | Wrong person | False accept | Timeout | Total |
|---|---|---|---|---|---|---|---|
| normal | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

## Confusion matrix (all conditions)

Rows are who stood at the door; columns are what the system answered.

| Expected \ Answered | Unknown | Timeout | Total |
|---|---|---|---|

## Confidence by outcome

The similarity score the camera reported with each named answer. Unknown answers carry no score, so rejects are not listed.

No answered attempts.

## Speed (mean ± standard deviation)

| Condition | Samples (1/s) | LCD display FPS | Camera send FPS | Face detection FPS | JPEG encode (ms) |
|---|---|---|---|---|---|
| normal | 46 | 5.0 ± 2.9 | 5.4 ± 3.4 | 15.7 ± 0.4 | 40 ± 4 |

Only samples taken while the camera was streaming are counted. The web dashboard's FPS is read from its LIVE badge.
