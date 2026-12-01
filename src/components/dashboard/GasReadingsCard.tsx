import React, { useState } from 'react';
import {
  CartesianGrid,
  Line,
  LineChart,
  ReferenceLine,
  ResponsiveContainer,
  Tooltip,
  XAxis,
  YAxis,
} from 'recharts';
import { Maximize2, RefreshCw, Wind } from 'lucide-react';
import type { GasReading } from '@/types/dashboard';
import { lastSeenLabel, relativeTime } from '@/utils/time';
import Sparkline from '@/components/glass/Sparkline';

/* The hub's particle sensor (PMS5003). It is the only board in the house
   that measures PM2.5; the room sensors measure carbon monoxide. */
export interface HubAirReading {
  name: string;
  online: boolean;
  last_seen: string | null;
  pm25: number | null;
  pm10: number | null;
  aqi: number | null;
  /** PM2.5 over the past day, oldest first. */
  history: number[];
}

/* US EPA AQI bands. Routine bands stay quiet; colour is kept for the bands
   that call for a decision (CLAUDE.md: semantic colour only for status). */
function aqiBand(aqi: number): { label: string; chip: string } {
  if (aqi <= 50) return { label: 'Good', chip: 'g-chip g-chip--ok' };
  if (aqi <= 100) return { label: 'Moderate', chip: 'g-chip' };
  if (aqi <= 150) return { label: 'Unhealthy for sensitive groups', chip: 'g-chip g-chip--warn' };
  if (aqi <= 200) return { label: 'Unhealthy', chip: 'g-chip g-chip--crit' };
  if (aqi <= 300) return { label: 'Very unhealthy', chip: 'g-chip g-chip--crit' };
  return { label: 'Hazardous', chip: 'g-chip g-chip--crit' };
}

interface GasReadingsCardProps {
  gasReadings: GasReading[];
  /** Hub particle reading for the compact card's headline. Undefined while loading, null when there is no hub. */
  hubAir?: HubAirReading | null;
  isExpanded?: boolean;
  /* See TemperatureCard: the modal draws the pane and the title, so the
     header here would repeat both — and its refresh icon would sit a few
     pixels from the labelled Refresh beside the sensor tabs. */
  hideHeader?: boolean;
  onRefresh?: () => void;
  /** Opens the expanded view; shown as the header's expand button. */
  onExpand?: () => void;
}

const chartMargins = { top: 18, right: 22, left: 6, bottom: 18 };

/* One definition for every view in this card. The collapsed list already
   suppressed the number for a sensor that has stopped reporting; the expanded
   views did not, so the same sensor that read "No reading · last seen 3h ago"
   in the card read "0 ppm" under a green "safe" chip once you opened it. On a
   gas sensor that is the worst possible failure mode: silence rendered as an
   all-clear. `status` is not safe to fall back on — it is computed from the
   last persisted ppm, so it stays "safe" forever after the sensor dies. */
const isStale = (reading: GasReading) => reading.online === false;

export function GasReadingsCard({ gasReadings, hubAir, isExpanded = false, hideHeader = false, onRefresh, onExpand }: GasReadingsCardProps) {
  const [selectedSensor, setSelectedSensor] = useState<string | null>(null);
  const [refetching, setRefetching] = useState(false);

  const handleRefresh = async () => {
    if (onRefresh) {
      setRefetching(true);
      await onRefresh();
      setRefetching(false);
    }
  };

  const getStatusTokenClass = (status: GasReading['status']) => {
    switch (status) {
      case 'safe':
        return 'is-ok';
      case 'warning':
        return 'is-warn';
      case 'danger':
        return 'is-crit';
      default:
        return '';
    }
  };

  const getChipClass = (status: GasReading['status']) => {
    switch (status) {
      case 'safe':
        return 'g-chip g-chip--ok';
      case 'warning':
        return 'g-chip g-chip--warn';
      case 'danger':
        return 'g-chip g-chip--crit';
      default:
        return 'g-chip';
    }
  };

  const getMeterClass = (status: GasReading['status']) => {
    if (status === 'danger') return 'is-crit';
    if (status === 'warning') return 'is-warn';
    return '';
  };

  const selectedReading = selectedSensor
    ? gasReadings.find(reading => reading.sensor_id === selectedSensor)
    : null;

  const readingAverage = selectedReading
    ? selectedReading.history.reduce((sum, h) => sum + h.value, 0) / Math.max(selectedReading.history.length, 1)
    : 0;

  const selectedStale = selectedReading ? isStale(selectedReading) : false;

  return (
    <div className={hideHeader ? 'g-stack' : 'g-pane g-card'}>
      {!hideHeader && (
        <header>
          <div className="g-row">
            <Wind size={20} aria-hidden="true" />
            <h3>Air quality</h3>
          </div>
          {/* The dashboard refreshes these readings every few seconds; the
              header button opens the detail view instead. */}
          {onExpand && (
            <button
              className="g-icon-btn"
              type="button"
              onClick={(e) => { e.stopPropagation(); onExpand(); }}
              aria-label="Open air quality details"
              title="Open air quality details"
            >
              <Maximize2 size={16} aria-hidden="true" />
            </button>
          )}
        </header>
      )}

      {!isExpanded ? (
        <div className="g-stack">
          {hubAir && (
            <div>
              {hubAir.online && hubAir.pm25 != null ? (
                <>
                  <div className="g-metric-lg g-num">
                    {hubAir.pm25.toFixed(0)}
                    <sup>µg/m³</sup>
                  </div>
                  <p className="g-sub g-row g-row--wrap" style={{ gap: '6px' }}>
                    <span>
                      PM2.5 · {hubAir.name}
                      {hubAir.pm10 != null && ` · PM10 ${hubAir.pm10.toFixed(0)}`}
                      {hubAir.aqi != null && ` · AQI ${hubAir.aqi.toFixed(0)}`}
                    </span>
                    {hubAir.aqi != null && <span className={aqiBand(hubAir.aqi).chip}>{aqiBand(hubAir.aqi).label}</span>}
                  </p>
                  <Sparkline
                    values={hubAir.history}
                    label={`PM2.5 over the past day, between ${Math.min(...hubAir.history, hubAir.pm25).toFixed(0)} and ${Math.max(...hubAir.history, hubAir.pm25).toFixed(0)} micrograms per cubic metre`}
                  />
                </>
              ) : (
                <>
                  <div className="g-metric-lg g-num g-dim">&mdash;</div>
                  <p className="g-sub">
                    PM2.5 · {hubAir.name} is not reporting
                    {hubAir.last_seen && ` · last seen ${relativeTime(hubAir.last_seen)}`}
                  </p>
                </>
              )}
            </div>
          )}

          {/* The room sensors have no particle sensor; what they measure is
              carbon monoxide, so say so instead of leaving a bare "ppm". */}
          {hubAir && gasReadings.length > 0 && <p className="g-label" style={{ margin: 'var(--s-2) 0 0' }}>Carbon monoxide</p>}

          {gasReadings.length > 0 ? (
            gasReadings.map(reading => {
              /* An offline sensor gets no number at all. Its last persisted
                 value is often 0, and a greyed "0 ppm" still reads as zero
                 at a glance — which is the opposite of the truth, that we
                 have not heard from it. On a gas sensor that matters. */
              const stale = reading.online === false;
              const pct = stale ? 0 : Math.max(0, Math.min(100, Math.round((reading.ppm / 500) * 100)));
              return (
                <div key={reading.sensor_id}>
                  <div className="g-meter-row">
                    <span className={stale ? 'g-dim' : undefined}>{reading.location}</span>
                    {stale ? (
                      <b className="g-dim" style={{ fontWeight: 400, fontSize: '12.5px' }}>
                        No reading · last seen {relativeTime(reading.last_seen)}
                      </b>
                    ) : (
                      <b className={getStatusTokenClass(reading.status)}>{reading.ppm.toFixed(0)} ppm</b>
                    )}
                  </div>
                  <div className="g-meter">
                    {!stale && (
                      <>
                        <i className={getMeterClass(reading.status)} style={{ width: `${pct}%` }} />
                        <span className="g-meter__limit" style={{ left: '30%' }} />
                      </>
                    )}
                  </div>
                </div>
              );
            })
          ) : !hubAir ? (
            <div className="g-empty">
              <strong>No air readings</strong>
              <p>No gas sensors have reported yet.</p>
            </div>
          ) : null}
        </div>
      ) : (
        <div className="g-stack">
          <div className="g-row g-row--between g-row--wrap">
            <div className="g-seg" data-choice aria-label="Gas sensors">
              <button
                type="button"
                aria-current={selectedSensor === null ? 'true' : undefined}
                onClick={() => setSelectedSensor(null)}
              >
                Overview
              </button>
              {gasReadings.map(reading => (
                <button
                  type="button"
                  key={reading.sensor_id}
                  aria-current={selectedSensor === reading.sensor_id ? 'true' : undefined}
                  onClick={() => setSelectedSensor(reading.sensor_id)}
                >
                  {reading.location}
                </button>
              ))}
            </div>
            <button
              className="g-btn g-btn--ghost"
              onClick={(e) => { e.stopPropagation(); handleRefresh(); }}
              disabled={refetching}
              aria-busy={refetching}
            >
              <RefreshCw size={16} aria-hidden="true" />
              Refresh
            </button>
          </div>

          {selectedReading ? (
            <>
              <div className="g-grid g-grid--3">
                <div className={`g-tile ${selectedStale ? '' : getStatusTokenClass(selectedReading.status)}`}>
                  <p className="g-label">Now</p>
                  {selectedStale ? (
                    <div className="g-metric-word is-off"><i />No reading</div>
                  ) : (
                    <div className="g-metric-sm g-num">{selectedReading.ppm.toFixed(0)}<small>ppm</small></div>
                  )}
                </div>
                <div className="g-tile">
                  <p className="g-label">24h average</p>
                  {/* An empty history averages to 0, which is the same lie as a
                      stale 0 ppm. No samples means no average. */}
                  {selectedReading.history.length ? (
                    <div className="g-metric-sm g-num">{readingAverage.toFixed(0)}<small>ppm</small></div>
                  ) : (
                    <div className="g-metric-word is-off"><i />No samples</div>
                  )}
                </div>
                <div className="g-tile">
                  <p className="g-label">Status</p>
                  <span className={selectedStale ? 'g-chip' : getChipClass(selectedReading.status)}>
                    {selectedStale ? 'Not reporting' : selectedReading.status}
                  </span>
                  {selectedStale && <p className="g-sub">{lastSeenLabel(selectedReading.last_seen)}</p>}
                </div>
              </div>
              {/* The line is real history either way, so it stays — but with a
                  dead sensor it ends at last contact and flatlines nowhere near
                  "now", which reads as a calm recent trace unless it is said. */}
              {selectedStale && selectedReading.history.length > 0 && (
                <p className="g-sub">
                  This sensor has stopped reporting. The trace ends at its last
                  contact, {relativeTime(selectedReading.last_seen)} — nothing after that is measured.
                </p>
              )}
              {selectedReading.history.length === 0 ? (
                <div className="g-empty">
                  <strong>No history to plot</strong>
                  <p>
                    {selectedStale
                      ? `${selectedReading.location} has not sent a reading in the past day.`
                      : `${selectedReading.location} has not sent enough readings yet.`}
                  </p>
                </div>
              ) : (
              <div className={selectedReading.status === 'safe' ? 'g-chart' : 'g-chart g-chart--warn'} role="img" aria-label={`${selectedReading.location} gas history over 24 hours`}>
                <ResponsiveContainer width="100%" height={360}>
                  <LineChart
                    data={selectedReading.history.map(h => ({
                      timestamp: new Date(h.timestamp).toLocaleTimeString(),
                      ppm: Number(h.value.toFixed(0)),
                    }))}
                    margin={chartMargins}
                  >
                    <CartesianGrid strokeDasharray="3 3" stroke="var(--hairline)" />
                    <XAxis dataKey="timestamp" tick={{ fill: 'var(--ink-3)', fontFamily: 'var(--mono)', fontSize: 11 }} stroke="var(--hairline)" interval="preserveStartEnd" />
                    <YAxis tick={{ fill: 'var(--ink-3)', fontFamily: 'var(--mono)', fontSize: 11 }} stroke="var(--hairline)" width={36} />
                    <ReferenceLine y={100} stroke="var(--warn)" strokeDasharray="5 4" label={{ value: 'warn 100', fill: 'var(--ink-3)', fontSize: 11 }} />
                    <ReferenceLine y={150} stroke="var(--crit)" strokeDasharray="5 4" label={{ value: 'danger 150', fill: 'var(--ink-3)', fontSize: 11 }} />
                    <Tooltip
                      contentStyle={{
                        background: 'var(--modal-bg)',
                        border: '1px solid var(--outline)',
                        borderRadius: 'var(--r-field)',
                        color: 'var(--ink)',
                        fontFamily: 'var(--font)',
                      }}
                      labelStyle={{ color: 'var(--ink-2)' }}
                    />
                    <Line type="monotone" dataKey="ppm" stroke="currentColor" strokeWidth={2.2} dot={false} activeDot={{ r: 5 }} />
                  </LineChart>
                </ResponsiveContainer>
              </div>
              )}
            </>
          ) : (
            <div className="g-grid g-grid--3">
              {gasReadings.map(reading => {
                const stale = isStale(reading);
                return (
                  <div key={reading.sensor_id} className={`g-tile ${stale ? '' : getStatusTokenClass(reading.status)}`}>
                    <div className="g-row g-row--between">
                      <p className="g-label">{reading.location}</p>
                      <span className={stale ? 'g-chip' : getChipClass(reading.status)}>
                        {stale ? 'Not reporting' : reading.status}
                      </span>
                    </div>
                    {stale ? (
                      /* A word, not a greyed number: "0 ppm" dimmed still reads
                         as zero at a glance, and zero is an all-clear. */
                      <div className="g-metric-word is-off"><i />No reading</div>
                    ) : (
                      <div className="g-metric-sm g-num">{reading.ppm.toFixed(0)}<small>ppm</small></div>
                    )}
                    <p className="g-sub">
                      ID {reading.sensor_id}
                      {/* No raw gas count here: it is an uncalibrated sensor
                          level, meaningless beside the CO ppm above it. When
                          the reading was taken is what a resident can use. */}
                      {stale
                        ? ` · ${lastSeenLabel(reading.last_seen).toLowerCase()}`
                        : reading.last_seen ? ` · updated ${relativeTime(reading.last_seen)}` : ''}
                    </p>
                  </div>
                );
              })}
            </div>
          )}
        </div>
      )}
    </div>
  );
}
