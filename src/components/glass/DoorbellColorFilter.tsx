/**
 * The door camera sends BGR-labelled image data. `.doorbell-color-corrected`
 * swaps red and blue back with this filter. It lived on the doorbell page
 * only, so a doorbell photo shown anywhere else (alerts, the home banner)
 * came out blue-skinned. Rendered once from the root layout so every page
 * can use the class.
 */
export default function DoorbellColorFilter() {
  return (
    <svg className="doorbell-color-filter" aria-hidden="true" width="0" height="0" style={{ position: 'absolute' }}>
      <defs>
        <filter id="doorbell-swap-red-blue" colorInterpolationFilters="sRGB">
          <feColorMatrix
            type="matrix"
            values="0 0 1 0 0
                    0 1 0 0 0
                    1 0 0 0 0
                    0 0 0 1 0"
          />
        </filter>
      </defs>
    </svg>
  );
}
