#include "driver/escaping/escape_sequences.h"

#include <gtest/gtest.h>

#include <clocale>

TEST(EscapeSequencesCase, ParseIdent1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(abc, SQL_BIGINT)})"),
        "SELECT SUM(CAST(abc AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent2) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(`abc`, SQL_BIGINT)})"),
        "SELECT SUM(CAST(`abc` AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent3) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(`0 a b $ c`, SQL_BIGINT)})"),
        "SELECT SUM(CAST(`0 a b $ c` AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent4) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(abc.`0 a b $ c`, SQL_BIGINT)})"),
        "SELECT SUM(CAST(abc.`0 a b $ c` AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent5) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(`0 a b $ c`.abc, SQL_BIGINT)})"),
        "SELECT SUM(CAST(`0 a b $ c`.abc AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent6) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(abc.`0 a b $ c`.abc, SQL_BIGINT)})"),
        "SELECT SUM(CAST(abc.`0 a b $ c`.abc AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent7) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(`0 a b $ c`.abc.`0 a b $ c`, SQL_BIGINT)})"),
        "SELECT SUM(CAST(`0 a b $ c`.abc.`0 a b $ c` AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent_Negative1) {
    // Although this is not correct SQL, this is allowed for flexibility - `0 a b $ c` can be an
    // expression, for example a + b / c. This flexibility is to avoid strictness where it can, due
    // to developer's, mistake throw out a correct expression.
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(0 a b $ c, SQL_BIGINT)})"),
        "SELECT SUM(CAST(0 a b $ c AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent_Negative2) {
    // Similarly to Negative1
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(.abc, SQL_BIGINT)})"),
        "SELECT SUM(CAST(.abc AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent_Negative3) {
    // Similarly to Negative1
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(.`abc`, SQL_BIGINT)})"),
        "SELECT SUM(CAST(.`abc` AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent_Negative4) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(abc., SQL_BIGINT)})"),
        "SELECT SUM({fn CONVERT(abc., SQL_BIGINT)})");
}

TEST(EscapeSequencesCase, ParseIdent_Negative5) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(`abc`., SQL_BIGINT)})"),
        "SELECT SUM({fn CONVERT(`abc`., SQL_BIGINT)})");
}

TEST(EscapeSequencesCase, ParseIdent_Negative6) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(abc..abc, SQL_BIGINT)})"),
        "SELECT SUM({fn CONVERT(abc..abc, SQL_BIGINT)})");
}

TEST(EscapeSequencesCase, ParseConvert1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1, SQL_BIGINT)}"), "SELECT CAST(1 AS Int64)");
}

TEST(EscapeSequencesCase, ParseConvert2) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(-1.2, SQL_BIGINT)}"), "SELECT CAST(-1.2 AS Int64)");
}

TEST(EscapeSequencesCase, ParseConvert3) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(amount, SQL_BIGINT)})"), "SELECT SUM(CAST(amount AS Int64))");
}

TEST(EscapeSequencesCase, ParseConvert4) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(Custom_SQL_Query.amount, SQL_BIGINT)})"),
        "SELECT SUM(CAST(Custom_SQL_Query.amount AS Int64))");
}

TEST(EscapeSequencesCase, ParseConvert5) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(`Custom_SQL_Query`.`amount`, SQL_BIGINT)})"),
        "SELECT SUM(CAST(`Custom_SQL_Query`.`amount` AS Int64))");
}

TEST(EscapeSequencesCase, ParseConvert6_0) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ROUND(1.1 + 2.4, 1)}"), "SELECT round(1.1 + 2.4, 1)");
}

TEST(EscapeSequencesCase, ParseConvert6) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT({fn ROUND(1.1 + 2.4, 1)}, SQL_BIGINT)}"), "SELECT CAST(round(1.1 + 2.4, 1) AS Int64)");
}

TEST(EscapeSequencesCase, ParseConvertSqlDate) {
  ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(col, SQL_DATE)}"),
            "SELECT CAST(col AS Date32)");
}

TEST(EscapeSequencesCase, ParseConvertSqlTypeDate) {
  ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(col, SQL_TYPE_DATE)}"),
            "SELECT CAST(col AS Date32)");
}

TEST(EscapeSequencesCase, ParseConcat) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT('a', 'b')}"), "SELECT concat('a', 'b')");

    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT(`table`.`field1`, `table`.`field1`)}"),
        "SELECT concat(`table`.`field1`, `table`.`field1`)");

    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT({fn CONCAT(`table`.`field1`, '.')}, `table`.`field1`)}"),
        "SELECT concat(concat(`table`.`field1`, '.'), `table`.`field1`)");
}

TEST(EscapeSequencesCase, ParseRound) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ROUND(1.1 + 2.4, 1)}"), "SELECT round(1.1 + 2.4, 1)");
}

TEST(EscapeSequencesCase, ParseFloor) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn FLOOR(1.1 + 2.4, 1)}"), "SELECT floor(1.1 + 2.4, 1)");
}

TEST(EscapeSequencesCase, ParsePower) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn POWER(`f_g38d`.`hsf_thkd_wect_fxge`,2)}"), "SELECT pow(`f_g38d`.`hsf_thkd_wect_fxge`,2)");
}

TEST(EscapeSequencesCase, ParseSqrt) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn SQRT(1 + 1)}"), "SELECT sqrt(1 + 1)");
}

TEST(EscapeSequencesCase, ParseAbs) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1 + 1)}"), "SELECT abs(1 + 1)");
}

TEST(EscapeSequencesCase, ParseAbsMinus) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(-1 + -1)}"), "SELECT abs(-1 + -1)");
}
TEST(EscapeSequencesCase, ParseAbsm1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(-1)}"), "SELECT abs(-1)");
}

TEST(EscapeSequencesCase, ParseAbs2) {
    ASSERT_EQ(
        replaceEscapeSequences("SELECT COUNT({fn ABS(`test.odbc1`.`err_orr_arr`)})"), "SELECT COUNT(abs(`test.odbc1`.`err_orr_arr`))");
}
TEST(EscapeSequencesCase, ParseAbs3) {
    ASSERT_EQ(replaceEscapeSequences("SELECT COUNT({fn ABS(`err_orr_arr`)})"), "SELECT COUNT(abs(`err_orr_arr`))");
}
TEST(EscapeSequencesCase, ParseAbs4) {
    ASSERT_EQ(replaceEscapeSequences(
                  "SELECT COUNT({fn ABS(`test.odbc1`.`err_orr_arr`)}) AS `TEMP_Calculation_559572257702191122__2716881070__0_`"),
        "SELECT COUNT(abs(`test.odbc1`.`err_orr_arr`)) AS `TEMP_Calculation_559572257702191122__2716881070__0_`");
}

TEST(EscapeSequencesCase, ParseTruncate) {
    ASSERT_EQ(replaceEscapeSequences("SELECT CAST({fn TRUNCATE(1.1 + 2.4, 1)} AS INTEGER) AS `yr_date_ok`"),
        "SELECT CAST(trunc(1.1 + 2.4, 1) AS INTEGER) AS `yr_date_ok`");
    //ASSERT_EQ(
    //    replaceEscapeSequences("SELECT CAST({fn TRUNCATE(EXTRACT(YEAR FROM `Custom_SQL_Query`.`date`),0)} AS INTEGER) AS `yr_date_ok`"),
    //          "TODO: convert extract() function"
    //);
}

TEST(EscapeSequencesCase, ParseCurdate1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CURDATE()}"), "SELECT today()");
}


TEST(EscapeSequencesCase, ParseTimestampdiff2) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPDIFF(SQL_TSI_DAY,CAST(`test`.`odbc1`.`datetime` AS DATE),{fn CURDATE()} )}"),
        "SELECT dateDiff('day',CAST(`test`.`odbc1`.`datetime` AS DATE),today() )");
}

TEST(EscapeSequencesCase, Parsetimestampdiff) {
    ASSERT_EQ(replaceEscapeSequences(
                  "SELECT {fn TIMESTAMPDIFF(SQL_TSI_DAY,CAST(`activity`.`min_activation_yabrowser` AS DATE),CAST(`activity`.`date` AS "
                  "DATE))} AS `Calculation_503558746242125826`, SUM({fn CONVERT(1, SQL_BIGINT)}) AS `sum_Number_of_Records_ok`"),
        "SELECT dateDiff('day',CAST(`activity`.`min_activation_yabrowser` AS DATE),CAST(`activity`.`date` AS DATE)) AS "
        "`Calculation_503558746242125826`, SUM(CAST(1 AS Int64)) AS `sum_Number_of_Records_ok`");
}

TEST(EscapeSequencesCase, ParseTimestampadd1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPADD(SQL_TSI_YEAR, 1, {fn CURDATE()})}"), "SELECT addYears( today(),  1)");
}

TEST(EscapeSequencesCase, ParseTimestampadd2) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn  TIMESTAMPADD(  SQL_TSI_YEAR  ,  1  ,  {fn  CURDATE()  }  )  }"),
        "SELECT addYears(  today()    ,   1  )");
}

TEST(EscapeSequencesCase, ParseTimestampadd3) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPADD(SQL_TSI_DAY,1,CAST({fn CURRENT_TIMESTAMP(0)} AS DATE))}"),
        "SELECT addDays(CAST(now64(0) AS DATE), 1)");
}

TEST(EscapeSequencesCase, ParseTimestampadd4) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPADD( SQL_TSI_DAY , 1 , CAST( {fn CURRENT_TIMESTAMP( 0 ) }  AS  DATE ) ) } "),
        "SELECT addDays( CAST( now64( 0 )  AS  DATE ) ,  1 ) ");
}

TEST(EscapeSequencesCase, ParseTimestampadd5) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPADD(SQL_TSI_DAY, CAST(CAST(1 AS DATE) AS DATE), 1)}"),
        "SELECT addDays( 1,  CAST(CAST(1 AS DATE) AS DATE))");
}

TEST(EscapeSequencesCase, ParseTimestampadd6) {
    ASSERT_EQ(
        replaceEscapeSequences(
            "SELECT {fn TIMESTAMPADD(SQL_TSI_DAY,(({fn MOD(({fn DAYOFWEEK(CAST(`publishers_report`.`install_date` AS DATE))}), 7)})),1)}"),
        "SELECT addDays(1, ((modulo((if(toDayOfWeek(CAST(`publishers_report`.`install_date` AS DATE)) = 7, 1, "
        "toDayOfWeek(CAST(`publishers_report`.`install_date` AS DATE)) + 1)), 7))))");
}

TEST(EscapeSequencesCase, ParseTimestampadd7) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPADD(SQL_TSI_HOUR,EXTRACT(HOUR FROM `abc`.`xyz`),CAST(`klm`.`nop` AS DATE))}"),
        "SELECT addHours(CAST(`klm`.`nop` AS DATE), EXTRACT(HOUR FROM `abc`.`xyz`))");
}

TEST(EscapeSequencesCase, ParseCurrentTimestamp1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CURRENT_TIMESTAMP}"), "SELECT now64()");
}
TEST(EscapeSequencesCase, ParseCurrentTimestamp2) {
    ASSERT_EQ(replaceEscapeSequences("SELECT  {fn  CURRENT_TIMESTAMP } "), "SELECT  now64() ");
}

TEST(EscapeSequencesCase, ParseExtract1) {
    ASSERT_EQ(replaceEscapeSequences(
                  "SELECT CAST({fn TRUNCATE(EXTRACT(YEAR FROM `odbc1`.`date`),0)} AS INTEGER) AS `yr_date_ok` FROM `test`.`odbc1`"),
        "SELECT CAST(trunc(EXTRACT(YEAR FROM `odbc1`.`date`),0) AS INTEGER) AS `yr_date_ok` FROM `test`.`odbc1`");
}

TEST(EscapeSequencesCase, ParseExtract2) {
    ASSERT_EQ(
        replaceEscapeSequences("SELECT CAST({fn TRUNCATE(EXTRACT(YEAR FROM `Custom_SQL_Query`.`date`),0)} AS INTEGER) AS `yr_date_ok`"),
        "SELECT CAST(trunc(EXTRACT(YEAR FROM `Custom_SQL_Query`.`date`),0) AS INTEGER) AS `yr_date_ok`"
        //"SELECT CAST(trunc(toYear(`Custom_SQL_Query`.`date`), 0) AS INTEGER) AS `yr_date_ok`"
    );
}

TEST(EscapeSequencesCase, ParseQuarter) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn QUARTER(`Custom_SQL_Query`.`date`)} AS `qr_sentDate_ok`"),
        "SELECT toQuarter(`Custom_SQL_Query`.`date`) AS `qr_sentDate_ok`");
}

TEST(EscapeSequencesCase, ParseDayOfWeek1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn DAYOFWEEK(`Custom_SQL_Query`.`date`)} AS `dw_sentDate_ok`"),
        "SELECT if(toDayOfWeek(`Custom_SQL_Query`.`date`) = 7, 1, toDayOfWeek(`Custom_SQL_Query`.`date`) + 1) AS `dw_sentDate_ok`");
}

TEST(EscapeSequencesCase, ParseDayOfWeek2) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn DAYOFWEEK(CAST('2018-04-15' AS DATE))}, 1, 'sun'"),
        "SELECT if(toDayOfWeek(CAST('2018-04-15' AS DATE)) = 7, 1, toDayOfWeek(CAST('2018-04-15' AS DATE)) + 1), 1, 'sun'");
}


TEST(EscapeSequencesCase, ParseCurrentTimestamp) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CURRENT_TIMESTAMP(0)} AS `timeStamp`"), "SELECT now64(0) AS `timeStamp`");
}


/* TODO?:
TEST(EscapeSequencesCase, ParseComplexDateExpr) {
    ASSERT_EQ(
        replaceEscapeSequences(
            "SELECT CAST({fn TRUNCATE(EXTRACT(YEAR FROM {fn TIMESTAMPADD(SQL_TSI_DAY,(-1 * ({fn DAYOFWEEK(`EmailDataD`.`sentDate`)} - 1)),CAST(`EmailDataD`.`sentDate` AS DATE))}),0)} AS INTEGER) AS `yr_Calculation_ok`"),
        "SELECT CAST(trunc(toYear(addDays(CAST(`EmailDataD`.`sentDate` AS DATE), (-1 *(toDayOfWeek(`EmailDataD`.`sentDate`) - 1)))), 0) AS INTEGER) AS `yr_Calculation_ok`"
    );
}

TEST(EscapeSequencesCase, ParseComplexDateExpr2) {
    ASSERT_EQ(
        replaceEscapeSequences(
            "WHERE (({fn TIMESTAMPADD(SQL_TSI_DAY,(-1 * ({fn DAYOFWEEK(`EmailDataD`.`sentDate`)} - 1)),CAST(`EmailDataD`.`sentDate` AS DATE))} >= {ts '2017-01-01 00:00:00'}) AND ({fn TIMESTAMPADD(SQL_TSI_DAY,(-1 *({fn DAYOFWEEK(`EmailDataD`.`sentDate`)} - 1)),CAST(`EmailDataD`.`sentDate` AS DATE))} < {ts '2018-01-01 00:00:00'}))"),
        "WHERE ((addDays(CAST(`EmailDataD`.`sentDate` AS DATE), (-1 *(toDayOfWeek(`EmailDataD`.`sentDate`) - 1))) >= toDateTime('2017-01-01 00:00:00')) AND (addDays(CAST(`EmailDataD`.`sentDate` AS DATE), (-1 *(toDayOfWeek(`EmailDataD`.`sentDate`) - 1))) < toDateTime('2018-01-01 00:00:00')))"
    );
}
*/

TEST(EscapeSequencesCase, ParameterizedFunctionCalls) {
    // A directly mapped function
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH(?)}"), "SELECT lengthUTF8(?)");

    // A custom mapped function
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(?, SQL_BIGINT)}"), "SELECT CAST(? AS Int64)");
}

TEST(EscapeSequencesCase, DateTime) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {t '15:04:05'}"), "SELECT cast('15:04:05' as Time)");

    ASSERT_EQ(replaceEscapeSequences("SELECT {d '2017-01-01'}"), "SELECT toDate32('2017-01-01')");

    ASSERT_EQ(replaceEscapeSequences("SELECT {ts '2017-01-01 10:01:01'}"), "SELECT toDateTime64('2017-01-01 10:01:01', 9)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {ts '2017-01-01 10:01:01.555'}"), "SELECT toDateTime64('2017-01-01 10:01:01.555', 9)");

    // Strange date format. Symbols after last dot shouldn't be cutted off.
    ASSERT_EQ(replaceEscapeSequences("SELECT {ts '2017.01.01 10:01:01'}"), "SELECT toDateTime64('2017.01.01 10:01:01', 9)");
}

TEST(EscapeSequencesCase, ClickHouseParametersInEscapeSequences) {
    ASSERT_EQ(replaceEscapeSequences("{fn BIT_LENGTH({odbc_positional_1:Nullable(String)})}"), "(length({odbc_positional_1:Nullable(String)}) * 8)");
}

TEST(EscapeSequencesCase, LCASE) {
    ASSERT_EQ(replaceEscapeSequences("{fn LCASE(`dm_ExperimentsData`.`Campaign`)}"), "lowerUTF8(`dm_ExperimentsData`.`Campaign`)");
}

TEST(EscapeSequencesCase, LTRIM) {
    ASSERT_EQ(replaceEscapeSequences("{fn LTRIM(`dm_ExperimentsData`.`Campaign`)}"),
        "replaceRegexpOne(`dm_ExperimentsData`.`Campaign`, '^\\\\s+', '')");
}

TEST(EscapeSequencesCase, BIT_LENGTH) {
    ASSERT_EQ(replaceEscapeSequences("{fn BIT_LENGTH('Hello World!')}"), "(length('Hello World!') * 8)");
}

TEST(EscapeSequencesCase, OperatorsWithoutSpaces) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1+2)}"), "SELECT abs(1+2)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(-1-2)}"), "SELECT abs(-1-2)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ROUND(10, 2*1)}"), "SELECT round(10, 2*1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH('a'||'b')}"), "SELECT lengthUTF8('a'||'b')");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1+2, SQL_BIGINT)}"), "SELECT CAST(1+2 AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn SPACE(1+1)}"), "SELECT repeat(' ', 1+1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPADD(SQL_TSI_DAY, 1+1, {d '2020-01-01'})}"),
        "SELECT addDays( toDate32('2020-01-01'),  1+1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {d '2020-01-01'}, {fn ABS(1+2)}"), "SELECT toDate32('2020-01-01'), abs(1+2)");
}

TEST(EscapeSequencesCase, ArraysInArguments) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT([1,2][2], SQL_INTEGER)}"), "SELECT CAST([1,2][2] AS Int32)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT([1, 2][2], SQL_INTEGER)}"), "SELECT CAST([1, 2][2] AS Int32)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT([[1, 2], [3]][1][2], SQL_INTEGER)}"),
        "SELECT CAST([[1, 2], [3]][1][2] AS Int32)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LOCATE('b', ['a', 'b'][2])}"),
        "SELECT position( ['a', 'b'][2],'b',accurateCast(1,'UInt64'))");
}

TEST(EscapeSequencesCase, SpacesInEscapeSequences) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1\v)}"), "SELECT abs(1\v)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn\tABS(1\r\n)}"), "SELECT abs(1\r\n)");
}

TEST(EscapeSequencesCase, QuotedTextInArguments) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH($$a)b$$)}"), "SELECT lengthUTF8($$a)b$$)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT($tag$a,b$tag$, SQL_VARCHAR)}"), "SELECT CAST($tag$a,b$tag$ AS String)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LOCATE('b', $$a,b$$)}"), "SELECT position( $$a,b$$,'b',accurateCast(1,'UInt64'))");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(\"a)b\")}"), "SELECT abs(\"a)b\")");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(\"a,b\", SQL_BIGINT)}"), "SELECT CAST(\"a,b\" AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(\"t\".\"a,b\", SQL_BIGINT)}"), "SELECT CAST(\"t\".\"a,b\" AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(`café`)}"), "SELECT abs(`café`)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {d 'a''b'}"), "SELECT toDate32('a''b')");
}

TEST(EscapeSequencesCase, CommentsInEscapeSequences) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1 /* ) */)}"), "SELECT abs(1 /* ) */)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1 /* , */, SQL_BIGINT)}"), "SELECT CAST(1 /* , */ AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1 -- ,\n, SQL_BIGINT)}"), "SELECT CAST(1 -- ,\n AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1, /* type */ SQL_BIGINT)}"), "SELECT CAST(1 AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn /* function */ ABS(1)}"), "SELECT abs(1)");
}

TEST(EscapeSequencesCase, UnclosedQuotedTextInArguments) {
    // The escape sequence fails, so the query is sent unchanged, also its other escape sequences.
    for (const std::string query : {
        "SELECT {fn ABS(1)}, {fn LENGTH('a)}",
        "SELECT {fn ABS(1)}, {fn LENGTH(\"a)}",
        "SELECT {fn ABS(1)}, {fn LENGTH(`a)}",
        "SELECT {fn ABS(1)}, {fn LENGTH($$a)}",
        "SELECT {fn ABS(1)}, {fn CONVERT($$a, SQL_VARCHAR)}",
        "SELECT {fn ABS(1)}, {fn ABS(1 /* )}",
        "SELECT {fn ABS(1)}, {p:$$}",
        "SELECT {fn ABS(1)}, {p:Enum8($$a)}",
        // A $tag$ that the escape sequence does not close: the server reads a heredoc when the query, also
        // after the translation, has the closing tag
        "SELECT {fn LENGTH($t$x)}{fn ABS(1)$t$)}",
        "SELECT {fn ABS($t$x)}, $t$",
        "SELECT {fn ABS({fn LENGTH($t$x)})}, $t$",
        "SELECT {fn DIFFERENCE($t$, 'Rupert')}",
        "SELECT {fn LENGTH($col$value)}",
        "SELECT {fn ABS(a.$t$x)}",
        "SELECT {fn ABS($t$x:1)}, $t$",
        "SELECT {fn ABS(a.:1)}",
    }) {
        ASSERT_EQ(replaceEscapeSequences(query), query);
    }
}

TEST(EscapeSequencesCase, BraceInQuotedTextOrComment) {
    // A '{' that the lexer reads as a part of a string literal, a comment, a quoted name or a heredoc makes the
    // escape sequence end before the '}' that ends its text. The escape fails, so the query is sent unchanged.
    for (const std::string query : {
        "SELECT {fn ABS(x /* { */)} AS a, 2 AS b -- }",
        "SELECT {fn CONCAT(x, \"{\")} AS a -- }\n, 2 AS b",
        "SELECT {fn LENGTH($${$$)} AS a, 2 AS b -- }",
        "SELECT {d '2020-01-01' /* { */} AS a, 2 AS b -- }",
        "SELECT {fn CONCAT(x, '{')}, {fn CONCAT(y, '}')}",
        "SELECT {fn LCASE(`{`)} AS a, 2 AS b -- }",
    }) {
        ASSERT_EQ(replaceEscapeSequences(query), query);
    }

    // Only spaces and comments follow the escape sequence in its text, so the escape is translated, and they are
    // kept: a line comment also hides the text after the '}' that ends the text
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(x /* { */)} -- }\nFROM t"), "SELECT abs(x /* { */) -- }\nFROM t");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(-2 /* { */)} -- } + 3"), "SELECT abs(-2 /* { */) -- } + 3");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(-2 /* { */)}  -- }\n+ 3"), "SELECT abs(-2 /* { */)  -- }\n+ 3");

    // The text ends in a comment that is not closed in it, so the escape fails
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(-2 /* { */)} /* } */ + 3"), "SELECT {fn ABS(-2 /* { */)} /* } */ + 3");

    // An escape sequence that the parser does not know is copied as it is, once. When it is in another escape
    // sequence, the outer escape sequence is copied as it is too.
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn FOO /* { */} -- }\n, 1"), "SELECT {fn FOO /* { */} -- }\n, 1");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn INSERT /* { */} -- }\n, 1"), "SELECT {fn INSERT /* { */} -- }\n, 1");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS({fn FOO /* { */})} -- }\n, 1"),
        "SELECT {fn ABS({fn FOO /* { */})} -- }\n, 1");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1)}, {fn FOO /* { */} -- }\n, 1"),
        "SELECT abs(1), {fn FOO /* { */} -- }\n, 1");
}

TEST(EscapeSequencesCase, JsonTextAndEmptyBraces) {
    // JSON text, for example in a string literal, looks like a `{name:type}` query parameter, and can have `{}`.
    // Both are copied as they are.
    for (const std::string query : {
        "INSERT INTO t FORMAT JSONEachRow {\"n\": 1, \"s\": \"hello\"} {}",
        "INSERT INTO t VALUES ('{\"e\" : \"a\"}'), ('{}')",
        "SELECT length(JSONMergePatch('{}', concat(repeat('{\"a\":', 100000), '1', repeat('}', 100000))))",
        "SELECT { /* c */ }, {}",
    }) {
        ASSERT_EQ(replaceEscapeSequences(query), query);
    }

    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1)}, '{}', {}"), "SELECT abs(1), '{}', {}");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1)}, '{ \"e\" : \"a\" }'"), "SELECT abs(1), '{ \"e\" : \"a\" }'");
    ASSERT_EQ(replaceEscapeSequences("SELECT { p : String }, {fn ABS(1)}"), "SELECT { p : String }, abs(1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS({ p : Int32 })}"), "SELECT abs({ p : Int32 })");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT(x, {})}"), "SELECT concat(x, {})");
    ASSERT_EQ(replaceEscapeSequences("SELECT { /* { */ } -- }\n, {fn ABS(1)}"), "SELECT { /* { */ } -- }\n, abs(1)");

    // A query parameter is the whole text in its braces
    ASSERT_EQ(replaceEscapeSequences("SELECT {d '2020-01-01' x : y}"), "SELECT {d '2020-01-01' x : y}");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1)}, {d '2020-01-01' x : y}"), "SELECT {fn ABS(1)}, {d '2020-01-01' x : y}");
}

TEST(EscapeSequencesCase, SpacesAndAsteriskAfterDotInArguments) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(\"t\". x )}"), "SELECT abs(\"t\". x )");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(t./* , */x)}"), "SELECT abs(t./* , */x)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT(\"t\".* )}"), "SELECT concat(\"t\".* )");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT(t.*, 'a')}"), "SELECT concat(t.*, 'a')");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(t. )}"), "SELECT {fn ABS(t. )}");
}

TEST(EscapeSequencesCase, TupleIndexesInArguments) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(t.1)}"), "SELECT abs(t.1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(\"t\".1 )}"), "SELECT abs(\"t\".1 )");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(`t`.1.2)}"), "SELECT abs(`t`.1.2)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(t.a.1, SQL_BIGINT)}"), "SELECT CAST(t.a.1 AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(t.1.a, SQL_BIGINT)}"), "SELECT CAST(t.1.a AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(t.1.)}"), "SELECT {fn ABS(t.1.)}");
}

TEST(EscapeSequencesCase, InsertFormatInlineData) {
    // The data after FORMAT <name> is not SQL, so it is sent as it is.
    ASSERT_EQ(replaceEscapeSequences("INSERT INTO t FORMAT TSV\n1\t{d '2020-01-01'}\n"), "INSERT INTO t FORMAT TSV\n1\t{d '2020-01-01'}\n");
    ASSERT_EQ(replaceEscapeSequences("INSERT INTO t FORMAT TSV\n2\t{fn UCASE(x)}\n"), "INSERT INTO t FORMAT TSV\n2\t{fn UCASE(x)}\n");
    ASSERT_EQ(replaceEscapeSequences("INSERT INTO t FORMAT TSV\n3\t{}\n"), "INSERT INTO t FORMAT TSV\n3\t{}\n");
    ASSERT_EQ(replaceEscapeSequences("INSERT INTO t FORMAT CSV\n4,\"{fn UCASE(x)}\"\n"), "INSERT INTO t FORMAT CSV\n4,\"{fn UCASE(x)}\"\n");
    ASSERT_EQ(replaceEscapeSequences("insert into db.t (id, s) settings async_insert = 1 format JSONEachRow {\"s\": \"{ts '2017-01-01 10:01:01'}\"}"),
        "insert into db.t (id, s) settings async_insert = 1 format JSONEachRow {\"s\": \"{ts '2017-01-01 10:01:01'}\"}");

    // VALUES, FORMAT Values and SELECT are SQL.
    ASSERT_EQ(replaceEscapeSequences("INSERT INTO t VALUES (5, {fn UCASE('x')})"), "INSERT INTO t VALUES (5, upperUTF8('x'))");
    ASSERT_EQ(replaceEscapeSequences("INSERT INTO t FORMAT Values (5, {fn UCASE('x')})"), "INSERT INTO t FORMAT Values (5, upperUTF8('x'))");
    ASSERT_EQ(replaceEscapeSequences("INSERT INTO t FORMAT `values` (5, {fn UCASE('x')})"), "INSERT INTO t FORMAT `values` (5, upperUTF8('x'))");
    ASSERT_EQ(replaceEscapeSequences("INSERT INTO t SELECT {fn UCASE('x')}"), "INSERT INTO t SELECT upperUTF8('x')");
}

TEST(EscapeSequencesCase, FindInsertFormatData) {
    const auto data_after = [] (const std::string & query, const std::string & prefix) {
        ASSERT_EQ(query.compare(0, prefix.size(), prefix), 0) << query;
        EXPECT_EQ(findInsertFormatData(query), std::optional<std::size_t>(prefix.size())) << query;
    };

    data_after("INSERT INTO t FORMAT TSV\n1\n", "INSERT INTO t FORMAT TSV");
    data_after("insert into t format CSV 1,2", "insert into t format CSV");
    data_after("INSERT INTO TABLE db.t FORMAT TSV\n", "INSERT INTO TABLE db.t FORMAT TSV");
    data_after("INSERT INTO `my db`.\"my t\" (a, `b c`) FORMAT \"TSV\"\n", "INSERT INTO `my db`.\"my t\" (a, `b c`) FORMAT \"TSV\"");
    data_after("INSERT INTO format FORMAT TSV\n", "INSERT INTO format FORMAT TSV");
    data_after("INSERT INTO t (format) FORMAT TSV\n", "INSERT INTO t (format) FORMAT TSV");
    data_after("INSERT INTO t SETTINGS a = 1, b = 'FORMAT x' FORMAT TSV\n", "INSERT INTO t SETTINGS a = 1, b = 'FORMAT x' FORMAT TSV");
    data_after("INSERT INTO t RETURNING (SELECT count() FROM t) FORMAT TSV\n", "INSERT INTO t RETURNING (SELECT count() FROM t) FORMAT TSV");
    data_after("INSERT INTO FUNCTION file('a.tsv', 'TSV') FORMAT TSV\n", "INSERT INTO FUNCTION file('a.tsv', 'TSV') FORMAT TSV");
    data_after("INSERT INTO FUNCTION s3('u') PARTITION BY (a % 2) FORMAT CSV\n", "INSERT INTO FUNCTION s3('u') PARTITION BY (a % 2) FORMAT CSV");
    data_after("WITH 1 AS x INSERT INTO t FORMAT TSV\n", "WITH 1 AS x INSERT INTO t FORMAT TSV");
    data_after("/* c */ INSERT -- c\nINTO t FORMAT TSV\n", "/* c */ INSERT -- c\nINTO t FORMAT TSV");
    data_after("INSERT INTO t FORMAT TSV\n'unclosed \"quote", "INSERT INTO t FORMAT TSV");
    data_after("INSERT INTO {target:Identifier} FORMAT TSV\nnorth@region", "INSERT INTO {target:Identifier} FORMAT TSV");
    data_after("INSERT INTO db.{t:Identifier} FORMAT TSV\n", "INSERT INTO db.{t:Identifier} FORMAT TSV");
    data_after("INSERT INTO dest (select) FORMAT TSV\n{fn UCASE(x)}", "INSERT INTO dest (select) FORMAT TSV");
    data_after("INSERT INTO dest (with, x) FORMAT TSV\n", "INSERT INTO dest (with, x) FORMAT TSV");
    data_after("WITH 1 AS insert INSERT INTO dest FORMAT TSV\nnorth@region", "WITH 1 AS insert INSERT INTO dest FORMAT TSV");
    data_after("WITH 1 AS select INSERT INTO dest FORMAT TSV\n", "WITH 1 AS select INSERT INTO dest FORMAT TSV");
    data_after("WITH insert AS (SELECT 1) INSERT INTO dest FORMAT TSV\n", "WITH insert AS (SELECT 1) INSERT INTO dest FORMAT TSV");
    data_after("INSERT INTO t SETTINGS a = @format, b = {v:UInt8}, c = -1 FORMAT TSV\n", "INSERT INTO t SETTINGS a = @format, b = {v:UInt8}, c = -1 FORMAT TSV");
    // With allow_settings_after_format_in_insert, SETTINGS can follow the format name.
    data_after("INSERT INTO dest FORMAT TSV SETTINGS max_threads = ?\nhello", "INSERT INTO dest FORMAT TSV SETTINGS max_threads = ?");
    data_after("INSERT INTO dest FORMAT TSV SETTINGS a = 1, b = 'x'\nhello", "INSERT INTO dest FORMAT TSV SETTINGS a = 1, b = 'x'");
    // Text that isn't a SETTINGS clause is data.
    data_after("INSERT INTO dest FORMAT TSV\nSETTINGS\tx\n", "INSERT INTO dest FORMAT TSV");
    data_after("INSERT INTO FUNCTION file('a') PARTITION BY format FORMAT TSV\n", "INSERT INTO FUNCTION file('a') PARTITION BY format FORMAT TSV");

    for (const std::string query : {
        "SELECT 1 FORMAT TSV",
        "INSERT INTO t VALUES (1)",
        "INSERT INTO t FORMAT Values (1)",
        "INSERT INTO t FORMAT VALUES (1)",
        "INSERT INTO t SELECT * FROM s FORMAT TSV",
        "INSERT INTO t (SELECT 1)",
        "INSERT INTO t FROM INFILE 'a.tsv' FORMAT TSV",
        "INSERT INTO t FORMAT",
        "INSERT INTO t FORMAT 'TSV'",
        "WITH 1 AS x SELECT x",
        "INSERT INTO 't' FORMAT TSV\n",
        "INSERT INTO d SETTINGS max_threads = @format SELECT ?",
        "INSERT INTO FUNCTION file('a', TSV, 'format String') PARTITION BY format SELECT ? WHERE 0",
        "INSERT INTO t FORMAT `V\\x61lues` (?)",
        "INSERT INTO t FORMAT \xE2\x80\x9CValues\xE2\x80\x9D (?)",
        "INSERT INTO t FORMAT \"values\" (?)",
        "WITH 1 AS insert SELECT 1",
        "",
    }) {
        EXPECT_EQ(findInsertFormatData(query), std::nullopt) << query;
    }
}

TEST(EscapeSequencesCase, FindInsertFormatDataIgnoresLocale) {
    // In a Turkish 8-bit locale, toupper('i') isn't 'I'. Keywords are ASCII and must still match.
    const std::string previous = std::setlocale(LC_CTYPE, nullptr);
    if (!std::setlocale(LC_CTYPE, "tr_TR.ISO8859-9") && !std::setlocale(LC_CTYPE, "tr_TR.ISO-8859-9"))
        GTEST_SKIP() << "no Turkish locale";

    const auto data_begin = findInsertFormatData("insert into t format TSV\nuser@tag");
    std::setlocale(LC_CTYPE, previous.c_str());
    EXPECT_EQ(data_begin, std::optional<std::size_t>(std::string("insert into t format TSV").size()));
}
