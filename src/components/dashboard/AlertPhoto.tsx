'use client';

import React, { useEffect, useState } from 'react';
import { X } from 'lucide-react';
import { ModalPortal } from '@/components/glass/ModalPortal';
import { useModalTransition } from '@/components/glass/useModalTransition';

/**
 * The doorbell snapshot behind an "Unknown person at the door" alert: a small
 * thumbnail in the row, and the full picture when it is pressed. The alert
 * only said someone unknown was there; the photo is how the resident decides
 * whether that matters.
 */

interface AlertPhotoProps {
  url: string;
  /** e.g. "Unknown person at the door" */
  title: string;
  /** e.g. "2m ago · Hall doorbell" */
  caption: string;
  size?: number;
  /** Fill the width of its container (the home banner) instead of a square thumbnail. */
  wide?: boolean;
}

export function AlertPhotoThumb({ url, title, caption, size = 44, wide = false }: AlertPhotoProps) {
  const [open, setOpen] = useState(false);
  const [failed, setFailed] = useState(false);
  const modal = useModalTransition(open ? { url, title, caption } : null);

  useEffect(() => {
    if (!open) return;
    /* Capture phase on window, so Escape closes this photo and not also the
       activity dialog it was opened from. */
    const onKey = (e: KeyboardEvent) => {
      if (e.key !== 'Escape') return;
      e.stopPropagation();
      setOpen(false);
    };
    window.addEventListener('keydown', onKey, true);
    return () => window.removeEventListener('keydown', onKey, true);
  }, [open]);

  // A photo that will not load is left out rather than drawn as a broken box.
  if (failed) return null;

  return (
    <>
      <button
        type="button"
        className={`alert-photo${wide ? ' alert-photo--wide' : ''}`}
        style={wide ? undefined : { width: size, height: size }}
        aria-label={`View doorbell photo: ${title}, ${caption}`}
        onClick={e => {
          // Rows sit inside cards that open on click; this opens the photo only.
          e.stopPropagation();
          setOpen(true);
        }}
        onKeyDown={e => e.stopPropagation()}
      >
        <img className="doorbell-color-corrected" src={url} alt="" loading="lazy" onError={() => setFailed(true)} />
      </button>

      {modal.render && modal.value && (
        <ModalPortal>
          <div
            className={modal.className}
            role="dialog"
            aria-modal="true"
            aria-label={modal.value.title}
            onClick={e => {
              e.stopPropagation();
              setOpen(false);
            }}
          >
            <div className="g-pane g-modal__card alert-photo__card" onClick={e => e.stopPropagation()}>
              <div className="g-modal__head">
                <div>
                  <h2>{modal.value.title}</h2>
                  <p>{modal.value.caption} · photo from the doorbell camera</p>
                </div>
                <button className="g-icon-btn" type="button" aria-label="Close" onClick={() => setOpen(false)}>
                  <X size={16} aria-hidden="true" />
                </button>
              </div>
              <div className="g-media alert-photo__full">
                <img className="doorbell-color-corrected" src={modal.value.url} alt={`Doorbell photo: ${modal.value.title}`} />
              </div>
            </div>
          </div>
        </ModalPortal>
      )}
    </>
  );
}
