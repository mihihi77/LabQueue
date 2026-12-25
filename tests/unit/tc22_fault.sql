-- Phase 4 TC22 test-only fixture. Run as an isolated LQ_TEST_ schema user.
WHENEVER SQLERROR EXIT FAILURE ROLLBACK
BEGIN
    IF SUBSTR(USER, 1, 8) <> 'LQ_TEST_' THEN
        RAISE_APPLICATION_ERROR(-20924, 'Use an isolated LQ_TEST_ schema');
    END IF;
END;
/
CREATE OR REPLACE TRIGGER lq_tc22_fault
BEFORE UPDATE OF status ON jobs
FOR EACH ROW
BEGIN
    IF :NEW.status = 'COMPLETED'
       AND :NEW.result IS NOT NULL
       AND DBMS_LOB.SUBSTR(:NEW.result, 100, 1)
           = '{"tc22_fault":true}'
    THEN
        RAISE_APPLICATION_ERROR(
            -20922, 'TC22 injected database failure');
    END IF;
END;
/
SHOW ERRORS TRIGGER lq_tc22_fault
DECLARE
    n NUMBER;
BEGIN
    SELECT COUNT(*) INTO n FROM user_objects
    WHERE object_name = 'LQ_TC22_FAULT'
      AND object_type = 'TRIGGER'
      AND status = 'VALID';
    IF n <> 1 THEN
        RAISE_APPLICATION_ERROR(-20923, 'TC22 trigger invalid');
    END IF;
END;
/
